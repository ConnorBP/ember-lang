// shader_core_test: @shader and shade() in the console core, no GL (docs/planning/plan_GPU_SHADERS.md 3.5, 5, 7).
//   - every rule broken once, with its message and line checked
//   - the CPU pictures are the same on the interpreter and on the JIT, and pinned (the maths are the console's own)
//   - the game sees nothing of a shader: pget reads 0 where one draws, and the units do not depend on what the shader does
//   - globals are those of the `shade` call, not of the end of the tick
//   - a cart without a shader sees none of the new names; a cart with one keeps its own functions of the same names
// Prints "shader_core_test: PASS" on success.
#include <fstream>
#include <iterator>
#include <cstdint>
#include <cstdio>
#include <unistd.h>
#include <cstdlib>
#include <clocale>
#include <cstring>
#include <string>
#include <vector>

#include <chrono>
#include <ctime>
#include <limits>
#include <regex>
#include <set>
#include <unordered_map>
#include "ember_console.hpp"
#include "console_shader_scan.hpp"
#include "console_noise.hpp"
#include "console_shader.hpp"

namespace {

const char* kRepo = ".";
const char* kNoisePin = "16165a11678f5d8d";   // FNV-1a of 4,096 samples of the twin (console_noise.hpp); a change of any formula or constant must be on purpose
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
  ++g_checks;
  if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); }
}

uint32_t fnv(const uint8_t* p, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
  return h;
}

int load(const std::string& src, int backend = 1) {
  ec_set_backend(backend);
  char* buf = ec_src_buffer(int(src.size()));
  std::memcpy(buf, src.data(), src.size());
  return ec_load(int(src.size()), 1);
}
std::string diag() { return std::string(ec_diag_ptr(), size_t(ec_diag_len())); }

// the first blocking record: "kind\tline\tcol\tmessage"
bool diag_is(int line, const std::string& msg_part, std::string* got = nullptr) {
  const std::string d = diag();
  size_t i = 0;
  while (i < d.size()) {
    size_t e = d.find('\n', i);
    if (e == std::string::npos) e = d.size();
    const std::string rec = d.substr(i, e - i);
    i = e + 1;
    if (rec.compare(0, 5, "sema\t") != 0 && rec.compare(0, 5, "load\t") != 0) continue;
    const size_t t1 = rec.find('\t'), t2 = rec.find('\t', t1 + 1), t3 = rec.find('\t', t2 + 1);
    const int ln = std::atoi(rec.substr(t1 + 1, t2 - t1 - 1).c_str());
    const std::string msg = rec.substr(t3 + 1);
    if (got) *got = rec;
    return ln == line && msg.find(msg_part) != std::string::npos;
  }
  return false;
}

struct Bad { const char* name; const char* src; int line; const char* msg; };

// Line numbers count from 1; every source starts with the cart's own text.
const Bad kBad[] = {
    {"the game's dice",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    return rnd(10);\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     3, "`rnd` is the game's dice: a shader must give the same picture whenever it is drawn. Use `hash(x as i64, y as i64) % 10`"},
    {"changing a global",
     "global score: i64 = 0;\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    score += 1;\n"
     "    return 3;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "a shader can only work out a colour, it cannot change `score`. Change it in tick, before `shade`"},
    {"drawing",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    rect(0, 0, 4, 4);\n"
     "    return 3;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     3, "`rect` draws, and a shader cannot draw. Return the colour of this pixel instead"},
    {"while",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut far: f32 = 0.0;\n"
     "    while (far < 40.0) { far += 1.0; }\n"
     "    return 3;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "a shader's loops need a fixed number of turns. Write `for (let mut i: i64 = 0; i < 64; i += 1)` and `break` when you are done"},
    {"a loop limit that can change",
     "global steps: i64 = 9;\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: i64 = 0;\n"
     "    for (let mut i: i64 = 0; i < steps; i += 1) { n += 1; }\n"
     "    return n;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     5, "`steps` can change, so the loop has no fixed limit. Use a number or a `const`"},
    {"recursion through a helper",
     "fn a(v: i64) -> i64 { return b(v) + 1; }\n"
     "fn b(v: i64) -> i64 { return a(v) + 1; }\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { return a(1); }\n"
     "@on_tick fn tick() { shade(s); }\n",
     1, "`a` ends up calling itself (`a`, `b`, `a`), which a graphics chip cannot do"},
    {"@grid without @shader",
     "@grid(8, 8)\n"
     "fn k(x: i64, y: i64) -> i64 { return 1; }\n"
     "@shader fn s(x: f32, y: f32) -> i64 { return 1; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     2, "`@grid(w, h)` goes with `@shader` on a function that fills a grid"},
    {"a float index of a grid read names the grid read",
     "@grid(8, 8) @shader fn k(x: i64, y: i64) -> i64 { return 1; }\n"
     "@shader fn s(x: f32, y: f32) -> i64 { return k[x, 2]; }\n"
     "@on_tick fn tick() { fill(k); shade(s); }\n",
     2, "the first index of a grid read `name[x, y]`: expected i64, got f32"},
    {"a float argument of before names before",
     "@shader fn s(x: f32, y: f32) -> i64 { return before(x, 2); }\n"
     "@on_tick fn tick() { shade(s); }\n",
     1, "arg 1 of 'before': expected i64, got f32"},
    {"writing to a grid names the author's line",
     "@grid(8, 8) global m: u8[64];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    m[1, 1] = 3;\n"
     "    return 1;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "a shader cannot write to an array or grid; it only reads them"},
    {"a fifth grid names the author's line",
     "@grid(4, 4) global a: u8[16];\n@grid(4, 4) global b: u8[16];\n@grid(4, 4) global c: u8[16];\n@grid(4, 4) global d: u8[16];\n@grid(4, 4) global e: u8[16];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let n: u8 = a[0, 0] + b[0, 0] + c[0, 0] + d[0, 0];\n"
     "    return (n + e[0, 0]) as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     9, "a shader can read 4 arrays; `e` is one more"},
    {"shade in a cart without a shader",
     "fn s(x: f32, y: f32) -> i64 { return 1; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     2, "`shade` needs the name of a function marked `@shader`, and this cart has none: write `@shader` in the line above `fn s`"},
    {"a cell used as a whole number",
     "global cells: u8[16];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let t: i64 = cells[3];\n"
     "    return t;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "write `cells[...] as i64` to convert"},
    {"an index of a game array that is not i64 names the array read",
     "global cells: u8[16];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let k: u8 = 3;\n"
     "    return cells[k] as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     5, "the index of `cells[...]`: expected i64, got u8; write `k as i64` to convert"},
    {"two kinds of number in one sum",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let k: i64 = 3;\n"
     "    let z: f32 = x * k;\n"
     "    return 1;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "write `k as f32` to convert"},
    {"a number of the wrong kind returned",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    return x * 2.0;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     3, "write `(the value) as i64` to convert"},
    {"a whole array as a value",
     "global cells: u8[16];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let t: i64 = cells;\n"
     "    return t;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "A shader reads one cell at a time"},
    {"walk with five things",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let h: Hit = walk(vox, vox_pos(), vox_ray(x, y), 64.0, 3.0);\n"
     "    return 1;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     3, "`walk` takes four things"},
    {"too much work",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: f32 = 0.0;\n"
     "    for (let mut i: i64 = 0; i < 100; i += 1) {\n"
     "        for (let mut j: i64 = 0; j < 100; j += 1) { n += sin(x * (i as f32) + y * (j as f32)); }\n"
     "    }\n"
     "    return n as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "steps for one pixel; the limit is 8,000. The loops in lines 4 and 5 multiply: lower one of them"},
    {"2 nested loops of 2,000,000,000 turns (the cost must not wrap)",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: f32 = 0.0f;\n"
     "    for (let mut i0: i64 = 0; i0 < 2000000000; i0 += 1) { for (let mut i1: i64 = 0; i1 < 2000000000; i1 += 1) {  n += 1.0f; }}\n"
     "    return n as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "steps for one pixel; the limit is 8,000."},
    {"3 nested loops of 2,000,000,000 turns (the cost must not wrap)",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: f32 = 0.0f;\n"
     "    for (let mut i0: i64 = 0; i0 < 2000000000; i0 += 1) { for (let mut i1: i64 = 0; i1 < 2000000000; i1 += 1) { for (let mut i2: i64 = 0; i2 < 2000000000; i2 += 1) {  n += 1.0f; }}}\n"
     "    return n as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "steps for one pixel; the limit is 8,000."},
    {"4 nested loops of 2,000,000,000 turns (the cost must not wrap)",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: f32 = 0.0f;\n"
     "    for (let mut i0: i64 = 0; i0 < 2000000000; i0 += 1) { for (let mut i1: i64 = 0; i1 < 2000000000; i1 += 1) { for (let mut i2: i64 = 0; i2 < 2000000000; i2 += 1) { for (let mut i3: i64 = 0; i3 < 2000000000; i3 += 1) {  n += 1.0f; }}}}\n"
     "    return n as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "steps for one pixel; the limit is 8,000."},
    {"5 nested loops of 2,000,000,000 turns (the cost must not wrap)",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: f32 = 0.0f;\n"
     "    for (let mut i0: i64 = 0; i0 < 2000000000; i0 += 1) { for (let mut i1: i64 = 0; i1 < 2000000000; i1 += 1) { for (let mut i2: i64 = 0; i2 < 2000000000; i2 += 1) { for (let mut i3: i64 = 0; i3 < 2000000000; i3 += 1) { for (let mut i4: i64 = 0; i4 < 2000000000; i4 += 1) {  n += 1.0f; }}}}}\n"
     "    return n as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "steps for one pixel; the limit is 8,000."},
    {"6 nested loops of 2,000,000,000 turns (the cost must not wrap)",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: f32 = 0.0f;\n"
     "    for (let mut i0: i64 = 0; i0 < 2000000000; i0 += 1) { for (let mut i1: i64 = 0; i1 < 2000000000; i1 += 1) { for (let mut i2: i64 = 0; i2 < 2000000000; i2 += 1) { for (let mut i3: i64 = 0; i3 < 2000000000; i3 += 1) { for (let mut i4: i64 = 0; i4 < 2000000000; i4 += 1) { for (let mut i5: i64 = 0; i5 < 2000000000; i5 += 1) {  n += 1.0f; }}}}}}\n"
     "    return n as i64;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "steps for one pixel; the limit is 8,000."},
    {"a comma index on an array that is not a grid",
     "global a: u8[16];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { return a[1, 2] as i64; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     3, "an index with commas is for an array marked with `@grid(w, h)`; this one is not"},
    {"a grid index with the wrong number of sides",
     "@grid(4, 4) global a: u8[16];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { return a[1, 2, 3] as i64; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     3, "`a` is marked @grid(4, 4): it has 2 sides, but this index has 3"},
    {"a grid with too few cells",
     "@grid(8, 8) global a: u8[16];\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { return a[1, 2] as i64; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     1, "@grid(8, 8) needs 64 cells, but `a` has 16"},
    {"a vector operator that is not defined",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { let a: vec3 = vec3(x, y, 1.0); let b: vec3 = a + 2.0; return b.x as i64; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     2, "this operator is not defined for vec3 and"},
    {"shade of a number",
     "global speed: i64 = 3;\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { return 3; }\n"
     "@on_tick fn tick() { shade(speed); }\n",
     4, "`shade` needs the name of a function marked `@shader`; `speed` is a number"},
    {"shade of a plain function",
     "fn plain(x: f32, y: f32) -> i64 { return 3; }\n"
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { return 3; }\n"
     "@on_tick fn tick() { shade(plain); }\n",
     4, "`shade` needs the name of a function marked `@shader`; `plain` is a function, but it is not marked `@shader`"},
    {"a wrong signature",
     "@shader\n"
     "fn s(x: i64, y: i64) -> i64 { return 3; }\n"
     "@on_tick fn tick() { }\n",
     2, "a shader takes the pixel as `(x: f32, y: f32)` and returns `i64`"},
    {"a wrong result",
     "@shader\n"
     "fn s(x: f32, y: f32) -> f32 { return 3.0; }\n"
     "@on_tick fn tick() { }\n",
     2, "a shader takes the pixel as `(x: f32, y: f32)` and returns `i64`"},
    {"a number beyond 32 bits",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { return 5000000000; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     2, "does not fit in 32 bits"},
    {"a shift beyond 32",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { let k: i64 = 3; return k << 40; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     2, "more than a shader's 32 bits"},
    {"a native that is not for shaders",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 { if (btn(1)) { return 1; } return 2; }\n"
     "@on_tick fn tick() { shade(s); }\n",
     2, "`btn` is not available in a shader"},
    {"a counter changed in the loop",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: i64 = 0;\n"
     "    for (let mut i: i64 = 0; i < 8; i += 1) { i += 1; n += 1; }\n"
     "    return n;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "is the loop's counter and may not be changed in the body"},
    {"a do loop",
     "@shader\n"
     "fn s(x: f32, y: f32) -> i64 {\n"
     "    let mut n: i64 = 0;\n"
     "    do { n += 1; } while (n < 4);\n"
     "    return n;\n"
     "}\n"
     "@on_tick fn tick() { shade(s); }\n",
     4, "a shader's loops need a fixed number of turns"},
};

const char kPlasma[] =
    "global t: f32 = 0.0;\n"
    "@shader\n"
    "fn plasma(x: f32, y: f32) -> i64 { return 11 + (sin(x * 0.08 + t) + sin(y * 0.1 + t) + sin((x + y) * 0.05 - t)) as i64; }\n"
    "@on_tick\n"
    "fn tick() { t += 0.05; shade(plasma); color(7); cursor(4, 4); text(\"PLASMA\"); }\n";

uint32_t run_ticks(const std::string& src, int ticks, int backend, int* max_units = nullptr) {
  const int rc = load(src, backend);
  if (rc < 0) { std::fprintf(stderr, "load failed: %s\n", diag().c_str()); return 0; }
  for (int i = 0; i < ticks; ++i) ec_tick(0);
  if (max_units) *max_units = ec_stat(0) >= 0 ? ec_stat(2) : 0;
  return fnv(ec_framebuffer(), 23040);
}

}  // namespace

// How many shaders a cart may have, how much chip text together, and the names the console keeps for itself (plan_GPU_SHADERS 10.1)
void limit_tests() {
  const auto said = [](const std::string& what, const std::string& src, const std::string& msg) {
    const int rc = load(src);
    ok(rc < 0 && diag().find(msg) != std::string::npos, what + " is refused: '" + msg + "' (got " + std::to_string(rc) + ": " + diag().substr(0, 200) + ")");
  };
  const auto file = [](const std::string& n) { std::ifstream f(std::string(kRepo) + "/console/tests/shaders_hostile/" + n, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), {}); };
  const auto many = [](int n, const std::string& head, const std::string& body) {
    std::string t = head;
    for (int i = 0; i < n; ++i) t += "@shader fn s" + std::to_string(i) + "(x: f32, y: f32) -> i64 { return (" + body + " + " + std::to_string(i) + ") & 15; }\n";
    return t + "@on_tick fn tick() { cls(1); shade(s0); }\n";
  };
  // the number of shaders
  said("a cart with 33 shaders", file("many_shaders.ember"), "a cart may have 32 shaders, and `s32` is one more");
  said("a cart with 5,000 shaders", many(5000, "", "x as i64"), "a cart may have 32 shaders");
  ok(load(many(32, "", "x as i64")) >= 0 && ec_shader_count() == 32, "32 shaders load (" + diag().substr(0, 120) + ")");
  ok(load(file("shaders_in_turn.ember")) >= 0 && ec_shader_count() == 32, "32 shaders in turn load (" + diag().substr(0, 120) + ")");
  // the chip text of all of them
  const std::string A(50, 'a'), B(50, 'b');   // (long names: much text, few steps)
  std::string big = "fn big(a0: i64, b0: i64) -> i64 {\n  let mut " + A + ": i64 = a0; let mut " + B + ": i64 = b0;\n";
  for (int i = 0; i < 130; ++i) big += "  " + A + " = (" + A + " * 3 + " + B + " + " + std::to_string(i % 97) + ") & 1023; " + B + " = (" + B + " + " + A + ") & 511;\n";
  big += "  return " + A + " + " + B + ";\n}\n";
  ok(load(many(8, big, "big(x as i64, y as i64)")) >= 0, "eight long shaders load (" + diag().substr(0, 200) + ")");
  long total = 0;
  for (int k = 0; k < ec_shader_count(); ++k) total += ec_shader_glsl_len(k);
  ok(total > 8 * 30000 && total < 1048576, "eight long shaders are " + std::to_string(total) + " bytes of program");
  said("32 long shaders", many(32, big, "big(x as i64, y as i64)"), "bytes of program together; the limit is 1,048,576");
  // the console's own names: no call of one, in any place a call can stand
  said("the turn counter by hand", file("inner_turn.ember"), "`__turn` begins with `__`: such names are the console's own");
  const std::string sh = "@shader fn s(x: f32, y: f32) -> i64 { return 3; }\n", tick = "@on_tick fn tick() { cls(1); shade(s); }\n";
  struct Place { const char* name; std::string src; };
  const Place places[] = {
      {"in the tick", sh + "@on_tick fn tick() { __shade(__shade_rect(0, 0, 160, 144), 0); }\n"},
      {"as an argument", sh + "@on_tick fn tick() { cls(__lit(3, 50)); shade(s); }\n"},
      {"in a cart without a shader", "@on_tick fn tick() { cls(1); __turn(1); }\n"},
      {"in a shader", "@shader fn s(x: f32, y: f32) -> i64 { return __lit(3, 50); }\n" + tick},
      {"in a helper nobody calls", sh + "fn h() -> i64 { return __turn(5); }\n" + tick},
      {"in a function literal", sh + "fn h() -> i64 { let f = fn(a: i64) -> i64 { return __turn(a); }; return f(3); }\n" + tick},
      {"in a namespace", sh + "namespace N { fn h() -> i64 { return __turn(5); } }\n" + tick},
      {"from the outermost scope", sh + "namespace N { fn h() -> i64 { return ::__turn(5); } }\n" + tick},
      {"in a loop's head", sh + "fn h() { for (let mut i: i64 = __turn(1); i < __turn(2); i += __turn(3)) { } }\n" + tick},
      {"in a choice", sh + "fn h(a: i64) -> i64 { return a > 0 ? 1 : __turn(a); }\n" + tick},
      {"in an index", sh + "global g_a: i64[4];\nfn h() -> i64 { return g_a[__turn(1)]; }\n" + tick},
      {"in a switch", sh + "fn h(a: i64) -> i64 { switch (a) { case 1: { return __turn(1); } default: { return 0; } } return 1; }\n" + tick},
      {"in try and catch", sh + "fn h() -> i64 { try { throw 1; } catch (e) { return __turn(e); } return 0; }\n" + tick},
      {"in a text", sh + "fn h() -> string { return f\"{__turn(1)}\"; }\n" + tick},
      {"in a global's first value", sh + "global g_a: i64 = __turn(1);\n" + tick},
      {"in a struct literal", sh + "struct P { a: i64; }\nfn h() -> i64 { let p: P = P{a: __turn(1)}; return p.a; }\n" + tick},
      {"in an array", sh + "fn h() -> i64 { let p: i64[2] = [1, __turn(1)]; return p[0]; }\n" + tick},
      {"behind a negation", sh + "fn h() -> i64 { return -__turn(1); }\n" + tick}};
  for (const Place& p : places) said(std::string("an inner name ") + p.name, p.src, "begins with `__`: such names are the console's own");
  // other ways to reach one without a call of its name: the language knows none of them
  for (const char* t : {"let f = &__turn; f(5);", "let f = __turn; f(5);", "(__turn)(5);", "(5).__turn();"})
    ok(load(sh + "@on_tick fn tick() { cls(1); " + t + " shade(s); }\n") < 0, std::string("an inner name cannot be had as `") + t + "`");
  ok(load(sh + "@on_tick fn tick() { let n: i64 = 3; text(f\"n {n}\"); shade(s); }\n") < 0 && diag().find("f-strings are not available here") != std::string::npos, "a text with a number in it is told of as before (" + diag().substr(0, 160) + ")");
  // names of the cart's own with one line in front, or two inside, are its own
  ok(load(sh + "fn _a(b: i64) -> i64 { return b; }\nfn a__b(b: i64) -> i64 { return b; }\n@on_tick fn tick() { cls(_a(1) + a__b(1)); shade(s); }\n") >= 0, "names with one underscore in front, or two inside, are the cart's (" + diag().substr(0, 200) + ")");
}

int main(int argc, char** argv) {
  for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--repo") kRepo = argv[i + 1];
  limit_tests();
  // ---- the rules, each broken once ----
  for (const Bad& b : kBad) {
    const int rc = load(b.src);
    std::string got;
    ok(rc < 0, std::string(b.name) + ": the cart is refused");
    ok(diag_is(b.line, b.msg, &got), std::string(b.name) + ": line " + std::to_string(b.line) + " says '" + b.msg + "' (got: " + got + ")" + (got.empty() ? " raw: " + diag().substr(0, 200) : std::string()));
  }

  ok(load("const W: i64 = 160;\n@grid(W, 72) @shader\nfn k(x: i64, y: i64) -> i64 { return 1; }\n@on_tick fn tick() { fill(k); }\n") < 0 && diag().find("an annotation takes the numbers or words themselves") != std::string::npos,
     "a constant as the grid's side is refused in plain words (" + diag().substr(0, 160) + ")");

  // ---- a stranger's cart with one huge expression is refused at once (the shader pass was quadratic: 8,000 terms took 11 s) ----
  {
    std::string e = "x";
    for (int i = 0; i < 20000; ++i) e += " + x * 0.5f";
    const std::string longsrc = "@shader\nfn s(x: f32, y: f32) -> i64 { return (" + e + ") as i64; }\n@on_tick fn tick() { shade(s); }\n";
    const auto t0 = std::chrono::steady_clock::now();
    const int rc = load(longsrc);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    ok(rc < 0, "a 20,000 term expression is refused");
    ok(diag().find("too deep") != std::string::npos, "a 20,000 term expression says it is too deep (got: " + diag().substr(0, 120) + ")");
    ok(secs < 5.0, "a 20,000 term expression is refused quickly (" + std::to_string(secs) + " s)");
  }

  // ---- bare, negative and computed numbers in a shader are f32 (they were f64 and refused: `-1.0`, `2.0 * 3.0`, `c ? 1.0 : 0.0`) ----
  {
    const char* bodies[] = {
        "let a: f32 = -1.0; return 3 + (a + x * 0.0) as i64 + 1;",
        "return 3 + (x * -0.5 + 40.0) as i64 % 4;",
        "let c: bool = x < -1.0; return c ? 4 : 5;",
        "return 3 + (clamp(x, -5.0, 5.0) + 6.0) as i64 % 4;",
        "let v: vec3 = vec3(-1.0, 0.0, 1.0); return 3 + (v.x + 2.0) as i64;",
        "let k: f32 = x < 50.0 ? 1.0 : 0.0; return 3 + k as i64;",
        "return 3 + (2.0 * 3.0) as i64 % 5;",
    };
    for (const char* b : bodies) {
      const std::string src = std::string("@shader\nfn s(x: f32, y: f32) -> i64 { ") + b + " }\n@on_tick fn tick() { shade(s); }\n";
      ok(load(src) >= 0, std::string("bare f32 numbers: ") + b + " (got: " + diag().substr(0, 160) + ")");
    }
    // the CPU result is what the number says
    ok(run_ticks("@shader\nfn s(x: f32, y: f32) -> i64 { let a: f32 = -1.0; return 5 + a as i64 * -2; }\n@on_tick fn tick() { shade(s); }\n", 1, 1) ==
           run_ticks("@shader\nfn s(x: f32, y: f32) -> i64 { return 7; }\n@on_tick fn tick() { shade(s); }\n", 1, 1),
       "bare f32 numbers: -1.0 is -1.0");
  }

  // ---- whole numbers wrap to 32 bits on the CPU as they do on a graphics chip (they were 64 bits: 50 to 96% of the pixels differed) ----
  {
    auto row = [&](const char* body, std::vector<int>* out) {
      const std::string src = std::string("@shader\nfn s(x: f32, y: f32) -> i64 { ") + body + " }\n@on_tick fn tick() { shade(s); }\n";
      if (load(src) < 0) { std::fprintf(stderr, "load failed: %s\n", diag().c_str()); return false; }
      ec_tick(0);
      const uint8_t* fb = ec_framebuffer();
      out->assign(fb, fb + 160);
      return true;
    };
    std::vector<int> got;
    auto w32 = [](int64_t v) { return int64_t(int32_t(uint32_t(uint64_t(v)))); };
    if (row("let a: i64 = (x as i64 + 1) * 2000000000; return (a / 1000000) & 15;", &got)) {
      bool same = true;
      for (int x = 0; x < 160; ++x) same = same && got[x] == int((w32((x + 1) * 2000000000LL) / 1000000) & 15);
      ok(same, "32-bit wrap: a product past 2^31, then divided");
    } else ok(false, "32-bit wrap: product cart loads");
    if (row("let a: i64 = (x as i64 + 1) * 2000000000; return a < 0 ? 3 : 9;", &got)) {
      bool same = true;
      for (int x = 0; x < 160; ++x) same = same && got[x] == (w32((x + 1) * 2000000000LL) < 0 ? 3 : 9);
      ok(same, "32-bit wrap: a product past 2^31, then compared");
    } else ok(false, "32-bit wrap: compare cart loads");
    if (row("let mut h: i64 = 7; h += 2000000000; h *= 3; return (h >> 28) & 15;", &got)) {
      int64_t h = 7; h = w32(h + 2000000000LL); h = w32(h * 3);
      ok(got[0] == int((h >> 28) & 15), "32-bit wrap: += and *= wrap");
    } else ok(false, "32-bit wrap: compound cart loads");
    if (row("let n: i64 = 33; return 1 << n;", &got)) ok(got[0] == (1 << (33 & 31)) % 16 || got[0] == ((1 << 1) & 15), "32-bit wrap: a shift count of 33 is 1");
    else ok(false, "32-bit wrap: shift cart loads");
    if (row("let a: u64 = (x as u64 + 1) * (2000000000 as u64); return ((a / (1000000 as u64)) & (15 as u64)) as i64;", &got)) {
      bool same = true;
      for (int x = 0; x < 160; ++x) same = same && got[x] == int((uint32_t(uint64_t(x + 1) * 2000000000ULL) / 1000000u) & 15u);
      ok(same, "32-bit wrap: u64 product wraps to 32 bits");
    } else ok(false, "32-bit wrap: u64 product cart loads");
    if (row("let mut h: u64 = 7; h += 2000000000; h *= 3; let s: u64 = 3000000000; let d: u64 = s + 2000000000; return (((h >> 28) ^ (d >> 28)) & (15 as u64)) as i64;", &got)) {
      uint32_t h = 7u; h += 2000000000u; h *= 3u;
      const uint32_t d = 3000000000u + 2000000000u;
      ok(got[0] == int(((h >> 28) ^ (d >> 28)) & 15u), "32-bit wrap: u64 sum, += and *= wrap to 32 bits");
    } else ok(false, "32-bit wrap: u64 compound cart loads");
    if (row("let n: u64 = 33; let u: u32 = 33; return (((1 as u64) << n) as i64) + (((1 as u32) << u) as i64);", &got))
      ok(got[0] == 4, "32-bit wrap: u64 and u32 shift count of 33 is 1 (got " + std::to_string(got[0]) + ")");
    else ok(false, "32-bit wrap: u64/u32 shift cart loads");
    if (row("let mut q: u64 = 100; let mut r: u64 = 100; let d: u64 = (x as u64) + 1; q /= d; r %= d; return ((q ^ r) & (15 as u64)) as i64;", &got)) {
      const std::string glsl(ec_shader_glsl(0), size_t(ec_shader_glsl_len(0)));
      ok(glsl.find("uint e_udiv(uint a,uint b)") != std::string::npos &&
         glsl.find("uint e_umod(uint a,uint b)") != std::string::npos &&
         glsl.find("e_udiv(e_q,") != std::string::npos &&
         glsl.find("e_umod(e_r,") != std::string::npos,
         "unsigned compound /= and %= emit e_udiv/e_umod");
    } else ok(false, "unsigned compound /= and %= cart loads");
    if (row("let f: f32 = x * 40000000.0 + 3000000000.0; return (f as i64 >> 27) & 15;", &got)) {
      bool same = true;
      for (int x = 0; x < 160; ++x) {
        float f = float(x) * 40000000.0f + 3000000000.0f;
        if (f > 2147483520.0f) f = 2147483520.0f;
        same = same && got[x] == int((int64_t(f) >> 27) & 15);
      }
      ok(same, "32-bit wrap: a float past 2^31 becomes the largest int");
    } else ok(false, "32-bit wrap: float cart loads");
    // sin keeps going past 100,000 (it was one flat colour there)
    if (row("return 8 + (sin(x * 0.08f + 100000.0f) * 7.0f) as i64;", &got)) {
      int distinct = 0; std::set<int> seen(got.begin(), got.end()); distinct = int(seen.size());
      ok(distinct > 4, "sin of a big argument is not one flat colour (" + std::to_string(distinct) + " colours)");
    } else ok(false, "sin cart loads");
  }

  // ---- a shader the CPU cannot finish says so on the screen (the voxel cart was a black picture with only the HUD) ----
  // The first version of this shader read a big grid in a loop and ran out of its budget; since indexing a big array is
  // no longer charged its size (GA-PERF-07) no loop inside the shader step limit runs out, so the pixel traps (a division by zero of a `u8`: a whole number of any width but `i64` still stops the pixel).
  {
    const std::string heavy =
        "@grid(64, 64, 64) global w: u8[262144];\n"
        "@shader fn s(x: f32, y: f32) -> i64 { let d: u8 = (x as i64 - x as i64) as u8; return 5 + (7 as u8 / d) as i64 + w[1, 2, 3] as i64; }\n"
        "@on_tick fn tick() { cls(2); shade(s); }\n";
    ok(load(heavy) >= 0, "a shader too heavy for the CPU still loads (got: " + diag().substr(0, 160) + ")");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    int white = 0, dark = 0;
    for (int yy = 3; yy < 10; ++yy) for (int xx = 3; xx < 40; ++xx) { white += fb[yy * 160 + xx] == 7; dark += fb[yy * 160 + xx] == 0; }
    ok(white > 10 && dark > 10, "a shader that stops on the CPU puts a line on the screen (" + std::to_string(white) + " text pixels, " + std::to_string(dark) + " strip pixels)");
    ok(fb[100 * 160 + 80] == 0, "and the rest of its pixels stay colour 0");
  }

  // ---- the work of one picture on the CPU has a limit: eight calls over the whole screen with a long loop in each stop with the same line on the screen ----
  {
    std::string heavy =
        "@shader fn slow(x: f32, y: f32) -> i64 { let mut a: f32 = x; for (let mut i: i64 = 0; i < 700; i += 1) { a = a * 0.99 + 0.5; } return dither(a, y) > 0.5 ? 3 : 4; }\n"
        "@on_tick fn tick() { cls(2); shade(slow);";
    for (int i = 0; i < 7; ++i) heavy += " shade(0, 0, 160, " + std::to_string(143 - i) + ", slow);";
    heavy += " }\n";
    ok(load(heavy, 0) >= 0, "a picture of eight heavy calls loads (got: " + diag().substr(0, 160) + ")");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    int white = 0, dark = 0;
    for (int yy = 3; yy < 10; ++yy) for (int xx = 3; xx < 40; ++xx) { white += fb[yy * 160 + xx] == 7; dark += fb[yy * 160 + xx] == 0; }
    ok(white > 10 && dark > 10, "its picture stops at the work limit with a line on the screen (" + std::to_string(white) + " text pixels, " + std::to_string(dark) + " strip pixels)");
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 3; ++i) { ec_tick(0); (void)ec_framebuffer(); }
    const double later = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    fb = ec_framebuffer();
    white = 0;
    for (int yy = 3; yy < 10; ++yy) for (int xx = 3; xx < 40; ++xx) white += fb[yy * 160 + xx] == 7;
    ok(white > 10 && later < 1.0, "its later pictures keep the line and cost no more work (" + std::to_string(later) + " s for three)");
  }

  // ---- the CPU picture: the same on the interpreter and the JIT, and pinned ----
  const uint32_t p_interp = run_ticks(kPlasma, 5, 1), p_jit = run_ticks(kPlasma, 5, 0);
  ok(p_interp != 0 && p_interp == p_jit, "plasma: the interpreter and the JIT draw the same picture");
  std::printf("plasma CPU picture after 5 ticks: %08x\n", p_interp);
  ok(p_interp == 0x5e99f2bau || std::getenv("SHADER_CORE_PRINT"), "plasma: the CPU picture is the pinned one (the console's own maths)");

  // ---- reading the picture every tick (a host does) gives the same pictures as reading it once, on both backends ----
  for (int be = 0; be < 2; ++be) {
    ok(load(kPlasma, be) >= 0, "plasma loads");
    std::vector<uint32_t> each;
    for (int i = 0; i < 6; ++i) { ec_tick(0); each.push_back(fnv(ec_framebuffer(), 23040)); }
    ok(each[0] != each[1] && each[1] != each[2], "plasma moves from tick to tick");
    ok(each[5] == run_ticks(kPlasma, 6, be), "reading the picture after every tick changes nothing (backend " + std::to_string(be) + ")");
  }

  // ---- the game sees nothing of a shader ----
  const std::string base =
      "global seen: i64 = 0;\n"
      "@shader\nfn f(x: f32, y: f32) -> i64 { BODY }\n"
      "@on_tick fn tick() {\n"
      "    cls(1);\n"
      "    shade(20, 20, 40, 40, f);\n"
      "    seen = 0;\n"
      "    for (let mut i: i64 = 0; i < 40; i += 1) { seen += pget(30 + i % 20, 30); }\n"
      "    pset(5, 5, seen);\n"
      "    pset(6, 5, zhidden());\n"
      "}\n";
  auto with_body = [&](const char* body) { std::string s = base; s.replace(s.find("BODY"), 4, body); return s; };
  int u_plain = 0, u_busy = 0;
  const uint32_t h1 = run_ticks(with_body("return 9;"), 2, 1, &u_plain);
  const uint32_t h2 = run_ticks(with_body("let mut n: f32 = 0.0; for (let mut i: i64 = 0; i < 50; i += 1) { n += sin(x * (i as f32)); } return 3 + (n as i64) % 4;"), 2, 1, &u_busy);
  ok(h1 != 0 && h2 != 0, "game-sees-nothing: both carts load");
  ok(u_plain == u_busy, "game-sees-nothing: the tick costs the same units whatever the shader does (" + std::to_string(u_plain) + " and " + std::to_string(u_busy) + ")");
  ec_shade_host(1);
  const uint32_t raw1 = run_ticks(with_body("return 9;"), 2, 1), raw2 = run_ticks(with_body("return 4;"), 2, 1);
  ec_shade_host(0);
  ok(raw1 == raw2, "game-sees-nothing: the raw framebuffer (shader pixels are holes) does not depend on the shader's colours");
  ok(h1 != h2, "game-sees-nothing control: the resolved pictures do differ");

  // ---- globals are those of the call ----
  const std::string at_call_a =
      "global t: f32 = 0.0;\n@shader fn f(x: f32, y: f32) -> i64 { return 4 + (t as i64); }\n"
      "@on_tick fn tick() { cls(1); t = 3.0; shade(f); t = 7.0; }\n";
  const std::string at_call_b =
      "global t: f32 = 0.0;\n@shader fn f(x: f32, y: f32) -> i64 { return 4 + (t as i64); }\n"
      "@on_tick fn tick() { cls(1); t = 3.0; shade(f); }\n";
  const std::string at_call_c =
      "global t: f32 = 0.0;\n@shader fn f(x: f32, y: f32) -> i64 { return 4 + (t as i64); }\n"
      "@on_tick fn tick() { cls(1); t = 7.0; shade(f); }\n";
  const uint32_t ca = run_ticks(at_call_a, 2, 1), cb = run_ticks(at_call_b, 2, 1), cc = run_ticks(at_call_c, 2, 1);
  ok(ca == cb, "globals as they were at the call: changing one after `shade` changes nothing");
  ok(ca != cc, "globals as they were at the call, control: a different value at the call does change the picture");

  // ---- a shader that returns -1 leaves the pixel as it was, and the call under it stays alive (the `-1` is a cast of a literal after sema: it was not seen,
  //      so a full-screen shader over another dropped the one under it, and the sky of a block world was gone) ----
  {
    const std::string two =
        "@shader fn under(x: f32, y: f32) -> i64 { return 7; }\n"
        "@shader fn over(x: f32, y: f32) -> i64 { if (x < 80.0) { return -1; } return 9; }\n"
        "@on_tick fn tick() { shade(under); shade(over); }\n";
    ok(load(two) >= 0, "a shader over a shader loads (got: " + diag().substr(0, 120) + ")");
    ec_tick(0);
    ok(ec_shade_count() == 2, "returning -1: both calls stay alive (" + std::to_string(ec_shade_count()) + ")");
    ok((ec_shader_info(1, 1) & 2) != 0, "returning -1 is seen as 'can leave a pixel'");
    ok(ec_framebuffer()[10 * 160 + 10] == 7 && ec_framebuffer()[10 * 160 + 100] == 9, "returning -1: the pixel under shows where the shader leaves it, the new colour elsewhere");
  }

  // ---- a negative number that went through a variable before `return` is a leave on the chip, so the processor keeps the pixel under it too (the return
  //      was only seen when the value showed a minus; a subtraction in a `let`, a parameter or a call passed unseen) ----
  {
    const std::string two =
        "@shader fn under(x: f32, y: f32) -> i64 { return 7; }\n"
        "fn pick(x: f32) -> i64 { return (x < 80.0) ? 0 - 1 : 9; }\n"
        "@shader fn over(x: f32, y: f32) -> i64 { let c: i64 = pick(x); return c; }\n"
        "@on_tick fn tick() { shade(under); shade(over); }\n";
    ok(load(two) >= 0, "a negative through a variable: the cart loads (got: " + diag().substr(0, 120) + ")");
    ec_tick(0);
    ok(ec_framebuffer()[10 * 160 + 10] == 7 && ec_framebuffer()[10 * 160 + 100] == 9, "a negative through a variable: the pixel under shows where the shader leaves it");
    const std::string three =
        "@shader fn under(x: f32, y: f32) -> i64 { return 7; }\n"
        "@shader fn over(x: f32, y: f32) -> i64 { let a: i64 = x as i64; let c: i64 = a - 80; return c; }\n"
        "@on_tick fn tick() { shade(under); shade(over); }\n";
    ok(load(three) >= 0, "a negative from a subtraction in a let: the cart loads (got: " + diag().substr(0, 120) + ")");
    ec_tick(0);
    ok(ec_framebuffer()[10 * 160 + 10] == 7, "a negative from a subtraction in a let: the pixel under shows (a positive one is a colour)");
    // what counts is the variable the line sees, and the chip's 32 bits
    const struct { const char* what; const char* over; } hidden[] = {
        {"a variable that changes", "@shader fn over(x: f32, y: f32) -> i64 { let mut c: i64 = 3; if (x < 80.0) { c = c - 9; } return c; }\n"},
        {"a global behind a let of the same name in an inner block", "global c: i64 = -1;\n@shader fn over(x: f32, y: f32) -> i64 { if (y > 200.0) { let c: i64 = 3; return c; } return c; }\n"},
        {"a sum past the chip's 32 bits", "@shader fn over(x: f32, y: f32) -> i64 { let a: i64 = 2147483647; let b: i64 = a + (x > -1.0 ? 1 : 0); return b; }\n"},
    };
    for (const auto& h : hidden) {
      const std::string src = "@shader fn under(x: f32, y: f32) -> i64 { return 7; }\n" + std::string(h.over) + "@on_tick fn tick() { shade(under); shade(over); }\n";
      const bool in = load(src) >= 0;
      ok(in, std::string(h.what) + ": the cart loads (got: " + diag().substr(0, 160) + ")");
      if (!in) continue;
      ec_tick(0);
      ok(ec_framebuffer()[10 * 160 + 10] == 7, std::string(h.what) + ": the pixel under shows (got " + std::to_string(ec_framebuffer()[10 * 160 + 10]) + ")");
    }
  }

  // ---- a returned value that cannot be negative keeps no picture under the call: with one, a chip draws the call in several passes instead of one, so a
  //      cart whose shader returns plain colours must not get it (ec_shade_info(0, 10): the call has a picture) ----
  {
    const struct { const char* ret; int pict; } rows[] = {
        {"return 7;", 0}, {"return -1;", 1}, {"return lit(3, (x * 9.0) as i64);", 0}, {"return n;", 1}, {"return n & 15;", 0}, {"return n % 16;", 1},
        {"return cells[3] as i64;", 0}, {"return (cells[3] as i64) - 1;", 1}, {"return 1 + clamp(floor(x), 1.0, 3.0) as i64;", 0}, {"return clamp(n, 0 - 2, 5);", 1},
        {"return max(n, 0);", 0}, {"return min(n, 5);", 1}, {"return max(n, 0) + 1;", 1}, {"return helper(x);", 0}, {"return worse(x);", 1},
        {"let c: i64 = helper(x) * 2; return c;", 0}, {"let mut c: i64 = 3; if (x > 9.0) { c = 0 - 3; } return c;", 1}, {"return deep(3, 100, x);", 0},
        {"return x > 80.0 ? 3 : 4;", 0}, {"return x > 80.0 ? 3 : n;", 1}, {"return (noise(x, y) * 7.0) as i64;", 0}, {"return (x * 0.1) as i64;", 1},
        {"return 300000 * 300000;", 1}, {"return (fract(x) / 0.5) as i64;", 1}, {"return (fract(x) / 2.0) as i64;", 0},
        {"return 11 + (sin(x) + sin(y) + sin(x + y)) as i64;", 0}, {"return 2 + (sin(x) + sin(y) + sin(x + y)) as i64;", 1},
        {"return 5 - (cos(x) * 3.0) as i64;", 0}, {"return 2 - (cos(x) * 3.0) as i64;", 1},
        {"return 1 + (0.0 - cos(x)) as i64;", 0},
    };
    for (const auto& w : rows) {
      const std::string src = "global n: i64 = 4;\nglobal cells: u8[16];\nfn helper(x: f32) -> i64 { if (x > 3.0) { return 5; } return lit(2, 50); }\n"
                              "fn worse(x: f32) -> i64 { if (x > 3.0) { return 5; } return n; }\n@shader fn s(x: f32, y: f32) -> i64 { " + std::string(w.ret) + " }\n"
                              "@on_tick fn tick() { shade(s); }\n";
      const bool in = load(src) >= 0;
      ok(in, std::string("`") + w.ret + "`: the cart loads (got: " + diag().substr(0, 160) + ")");
      if (!in) continue;
      ec_tick(0);
      ok(ec_shade_info(0, 10) == w.pict, std::string("`") + w.ret + "`: " + (w.pict ? "may be negative, the picture under it is kept" : "cannot be negative, no picture is kept"));
    }
  }

  // ---- a cart that never clears its screen: a shader whose value only may be negative keeps one call alive, not eight; one that says -1 keeps the picture of
  //      the ticks before (it asked for it), and what the game drew in the same tick is kept by both ----
  {
    const struct { const char* what; const char* ret; int calls; } rows[] = {
        {"a colour that may be negative", "return 11 + (sin(x * 0.08) * 3.0) as i64;", 1}, {"a remainder", "let mut a: i64 = 0; for (let mut i: i64 = 0; i < 4; i += 1) { a += i; } return a % 16;", 1},
        {"a plain colour", "return 7;", 1}, {"-1 beside a colour", "return x > 80.0 ? -1 : 7;", 8},
    };
    for (const auto& w : rows) {
      ok(load("@shader fn s(x: f32, y: f32) -> i64 { " + std::string(w.ret) + " }\n@on_tick fn tick() { shade(s); }\n") >= 0, std::string("never cleared, ") + w.what + ": the cart loads (got: " + diag().substr(0, 160) + ")");
      for (int t = 0; t < 12; ++t) ec_tick(0);
      ok(ec_shade_count() == w.calls, std::string("never cleared, ") + w.what + ": " + std::to_string(w.calls) + " calls are kept after twelve ticks (got " + std::to_string(ec_shade_count()) + ")");
    }
    ok(load("global k: i64 = 0;\n@shader fn a(x: f32, y: f32) -> i64 { return 5; }\n@shader fn b(x: f32, y: f32) -> i64 { let v: i64 = x as i64 - 80; return v; }\n"
            "@on_tick fn tick() { k += 1; if (k % 2 == 1) { shade(a); color(9); rect(0, 0, 160, 20); } shade(b); }\n") >= 0, "never cleared: a call under a call loads (got: " + diag().substr(0, 160) + ")");
    ec_tick(0);
    ok(ec_framebuffer()[10 * 160 + 10] == 9 && ec_framebuffer()[60 * 160 + 10] == 5, "never cleared: what was drawn in the same tick shows where the value is negative");
    ec_tick(0);
    ok(ec_framebuffer()[60 * 160 + 10] == 0, "never cleared: a call of the tick before counts as colour 0 (got " + std::to_string(ec_framebuffer()[60 * 160 + 10]) + ")");
  }

  // ---- `frame()` in the game's own code of a cart with a shader is the device's count (it was 0 there: the name is the shader's in the whole cart, and the
  //      shader's count was only set while a pixel was worked out; wyrm_grid and kiln_stack blink and decay by it) ----
  {
    const std::string fr =
        "@shader fn bars(x: f32, y: f32) -> i64 { return 1 + frame() % 8; }\n"
        "@on_tick fn tick() { cls(0); color(7); rect(frame() * 2, 2, 2, 2); shade(0, 8, 160, 136, bars); }\n";
    for (int host = 0; host < 2; ++host) {
      ok(load(fr) >= 0, "frame() in a cart with a shader loads (got: " + diag().substr(0, 120) + ")");
      ec_shade_host(host);
      for (int i = 0; i < 5; ++i) ec_tick(0);
      const uint8_t* fb = ec_framebuffer();
      ok(fb[2 * 160 + 10] == 7 && fb[2 * 160 + 0] == 0, std::string("frame() in the game of a shader cart counts the ticks") + (host ? " (a host draws the shaders)" : ""));
      if (!host) ok(fb[100 * 160 + 50] == 1 + 5 % 8, "frame() in a shader is the tick of its shade call");
      ec_shade_host(0);
    }
  }

  // ---- names ----
  const std::string own_names =
      "global lit: i64 = 5;\n"
      "fn noise(a: i64) -> i64 { return a * 2; }\n"
      "fn shade(a: i64) -> i64 { return a + 1; }\n"
      "@on_tick fn tick() { cls(1); pset(1, 1, noise(shade(lit))); }\n";
  ok(load(own_names) >= 0, "a cart without a shader keeps its own `lit`, `noise` and `shade`");
  const std::string own_names2 =
      "fn noise(a: i64) -> i64 { return a * 2; }\n"
      "@shader fn f(x: f32, y: f32) -> i64 { return noise(2); }\n"
      "@on_tick fn tick() { cls(1); shade(f); }\n";
  ok(load(own_names2) >= 0, "a cart with a shader keeps its own function `noise`");

  // ---- the eight-bytes-at-a-time scans of shade_compact against the plain loops ----
  {
    using namespace ember::console;
    uint64_t rng = 0x9e3779b97f4a7c15ull;
    auto next = [&] { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; };
    bool same = true;
    for (int round = 0; round < 400 && same; ++round) {
      std::vector<uint8_t> px(kFbBytes);
      const int mode = round % 4;   // 0 all plain, 1 sparse holes, 2 big uniform runs, 3 noise with every value
      for (int i = 0; i < kFbBytes; ++i) {
        const uint64_t r = next();
        if (mode == 0) px[size_t(i)] = uint8_t(r & 15);
        else if (mode == 1) px[size_t(i)] = (r % 97 == 0) ? uint8_t(16 + (r >> 8) % 9) : uint8_t((r >> 16) & 15);
        else if (mode == 2) px[size_t(i)] = uint8_t(((i / 24 + round) % 3 == 0) ? 16 + (i / 480) % 9 : (i / 7) & 15);
        else px[size_t(i)] = uint8_t(r);
      }
      const size_t n = 1 + size_t(next() % 9), lim = 1 + size_t(next() % n);
      std::vector<char> a(n, 0), b(n, 0);
      for (int i = 0; i < kFbBytes; ++i)
        if (px[size_t(i)] >= kHoleBase && size_t(px[size_t(i)] - kHoleBase) < lim) a[size_t(px[size_t(i)] - kHoleBase)] = 1;
      scan::mark_live(px.data(), lim, b.data());
      if (a != b) same = false;
      int remap[256];
      for (int& r : remap) r = int(next() % 40);
      std::vector<uint8_t> q = px;
      for (int i = 0; i < kFbBytes; ++i) if (q[size_t(i)] >= kHoleBase) q[size_t(i)] = uint8_t(remap[q[size_t(i)]]);
      scan::remap_px(px.data(), remap);
      if (q != px) same = false;
    }
    ok(same, "shade_compact's word scans mark and renumber exactly like the plain loops");
  }

  // ---- the size of the program written out in full (plan 10.1): helpers that call each other from both sides of a `?:` double it ----
  {
    auto chain = [](int levels) {
      std::string src = "fn h0(v: f32) -> f32 { return v * 2.0 + 1.0; }\n";
      for (int i = 1; i < levels; ++i)
        src += "fn h" + std::to_string(i) + "(v: f32) -> f32 { return v > 0.0 ? h" + std::to_string(i - 1) + "(v) : h" + std::to_string(i - 1) + "(v + 1.0); }\n";
      src += "@shader\nfn s(x: f32, y: f32) -> i64 { return (h" + std::to_string(levels - 1) + "(x) as i64) & 15; }\n@on_tick fn tick() { shade(s); }\n";
      return src;
    };
    ok(load(chain(4)) >= 0, "size count: 4 levels of helpers (16 copies) load (got: " + diag().substr(0, 160) + ")");
    const auto t0 = std::chrono::steady_clock::now();
    const int rc = load(chain(16));
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    ok(rc < 0, "size count: 16 levels of helpers (65,536 copies, 96 ns counted) are refused");
    const std::string d = diag();
    ok(d.find("written out in full this shader has more than 20,000 steps") != std::string::npos, "size count: the message names the limit (got: " + d.substr(0, 200) + ")");
    ok(d.find("`h0` is used in") != std::string::npos && d.find("places") != std::string::npos, "size count: the message names the helper that is used most (got: " + d.substr(0, 400) + ")");
    ok(secs < 3.0, "size count: refused quickly (" + std::to_string(secs) + " s)");
    // the control: one more branch level at a time, the limit sits between 10 and 12 levels
    int last_ok = 0;
    for (int n = 8; n <= 14; ++n) if (load(chain(n)) >= 0) last_ok = n;
    ok(last_ok >= 9 && last_ok <= 12, "size count: the limit falls between 9 and 12 levels (last that loads: " + std::to_string(last_ok) + ")");
  }

  // ---- `@shader(w, h)`: coarser pixels by the author's choice ----
  {
    const char* bad[] = {"@shader(0, 2)", "@shader(5, 1)", "@shader(2)", "@shader(1, 2, 3)"};
    for (const char* b : bad) {
      const std::string src = std::string("\n") + b + "\nfn s(x: f32, y: f32) -> i64 { return 3; }\n@on_tick fn tick() { shade(s); }\n";
      ok(load(src) < 0, std::string(b) + " is refused");
      std::string got;
      const bool right = diag_is(2, "`@shader(w, h)` takes the width and the height of one drawn pixel, each from 1 to 4 screen pixels: `@shader(2, 2)`", &got);
      ok(right || diag_is(3, "`@shader(w, h)` takes the width", &got), std::string(b) + " says what it takes (got: " + got + ")" + (got.empty() ? " raw: " + diag().substr(0, 200) : std::string()));
    }
    ok(load("\n@shader(a, b)\nfn s(x: f32, y: f32) -> i64 { return 3; }\n@on_tick fn tick() { shade(s); }\n") < 0, "@shader(a, b) is refused (the parser: " + diag().substr(0, 100) + ")");
    const std::string base = "@shader%s\nfn s(x: f32, y: f32) -> i64 { return 1 + ((x as i64 / 3 + y as i64 / 2) & 7); }\n@on_tick fn tick() { shade(s); }\n";
    auto cart = [&](const char* attr) { char b[512]; std::snprintf(b, sizeof b, base.c_str(), attr); return std::string(b); };
    ok(load(cart("(1, 1)")) >= 0, "@shader(1, 1) loads");
    ec_tick(0);
    std::vector<uint8_t> fine(ec_framebuffer(), ec_framebuffer() + 23040);
    ok(load(cart("(2, 3)")) >= 0, "@shader(2, 3) loads");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    bool blocks = true, differs = false;
    for (int y = 0; y < 144; ++y)
      for (int x = 0; x < 160; ++x) {
        if (fb[y * 160 + x] != fb[(y - y % 3) * 160 + (x - x % 2)]) blocks = false;   // every 2 x 3 block holds the colour of its corner
        if (fb[y * 160 + x] != fine[size_t(y * 160 + x)]) differs = true;
      }
    ok(blocks, "@shader(2, 3): every block of 2 x 3 pixels has one colour, the corner's");
    ok(differs, "@shader(2, 3): the picture is not the fine one (control)");
    ok(ec_shader_info(0, 6) == 2 && ec_shader_info(0, 7) == 3, "@shader(2, 3): ec_shader_info tells the pixel size");
    ok(std::strstr(ec_shader_glsl(0), "int(gl_FragCoord.x) / 2 * 2") != nullptr, "@shader(2, 3): the GLSL works the corner out");
  }

  // ---- loops with a way out are counted while they run (plan 10.1): over the 8,000 steps of a plain loop, they take their turns off a budget of 32,000 ----
  {
    std::string src;
    {
      FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/turns.ember").c_str(), "rb");
      ok(f != nullptr, "turns.ember is readable");
      if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    }
    ok(load(src) >= 0, "turn counter: a 120-turn walk of 36,000 steps loads (got: " + diag().substr(0, 200) + ")");
    const std::string glsl = ec_shader_count() > 0 ? ec_shader_glsl(0) : "";
    const size_t at = glsl.find("e_left-=");
    ok(at != std::string::npos, "turn counter: the GLSL takes each turn off e_left");
    ok(ec_shader_info(0, 8) == 1, "turn counter: ec_shader_info says the loops are counted");
    const int per_turn = at == std::string::npos ? 1 : std::atoi(glsl.c_str() + at + 8);
    ok(per_turn > 270 && per_turn < 400, "turn counter: a turn costs about 300 steps (" + std::to_string(per_turn) + ")");
    ok(ec_shader_info(0, 4) >= 32000 && ec_shader_info(0, 4) < 32200, "turn counter: the cost is the work outside the loops plus the budget the loops may take, not less (" + std::to_string(ec_shader_info(0, 4)) + ")");
    const uint32_t jit = run_ticks(src, 1, 1), interp = run_ticks(src, 1, 0);
    ok(jit == interp && jit != 0, "turn counter: the same picture on the JIT and on the interpreter");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    // x >= 80 never finds its end: it stops when the budget does, at turn floor(32000 / cost); the colour says how many turns it took
    const int turns_taken = 32000 / per_turn;
    const int want_far = 1 + (turns_taken & 14) / 2 + (turns_taken > 90 ? 7 : 0);
    ok(fb[70 * 160 + 150] == want_far, "turn counter: a pixel that never ends took " + std::to_string(turns_taken) + " turns, colour " + std::to_string(want_far) + " (got " + std::to_string(fb[70 * 160 + 150]) + ")");
    const int near_turns = 6 + 70 / 24;   // x < 80: breaks at turn i = 5 + y/24 (0-based): that many + 1 turns
    const int want_near = 1 + (near_turns & 14) / 2 + (near_turns > 90 ? 7 : 0);
    ok(fb[70 * 160 + 10] == want_near, "turn counter: a pixel that finds its end took " + std::to_string(near_turns) + " turns (colour " + std::to_string(want_near) + ", got " + std::to_string(fb[70 * 160 + 10]) + ")");
    // control: a cart whose loops cost the same but stand outside the limit and have no way out is refused as before
    std::string noexit = src;
    {
      const size_t i0 = noexit.find("        if (x < 80.0"), i1 = noexit.find('\n', i0);
      noexit.replace(i0, i1 - i0, "        n += 0;");
    }
    ok(load(noexit) < 0 && diag().find("steps for one pixel; the limit is 8,000") != std::string::npos, "turn counter: the same loop without a way out is refused (got: " + diag().substr(0, 160) + ")");
  }

  // ---- a function a shader reaches also runs in the game: its counted loops are counted only while a pixel is worked out ----
  {
    std::string src =
        "fn spin(w: f32) -> i64 {\n"
        "    let mut n: i64 = 0;\n"
        "    let mut a: f32 = 0.0;\n"
        "    for (let mut i: i64 = 0; i < 90; i += 1) {\n";
    for (int k = 0; k < 40; ++k) src += "        a += w * 0.00" + std::to_string(10 + k) + "; a += w * 0.0001;\n";
    src +=  "        n += 1;\n"
            "        if (w < 0.0) { break; }\n"
            "    }\n"
            "    return n;\n"
            "}\n"
            "@shader\n"
            "fn s(x: f32, y: f32) -> i64 { return 1 + spin(x) % 7; }\n"
            "@on_tick fn tick() { shade(s); pset(0, 0, 1 + spin(1.0) % 14); }\n";
    int pix[2] = {0, 0};
    for (int host = 0; host < 2; ++host) {
      ok(load(src) >= 0, "turn counter in the game: the cart loads (got: " + diag().substr(0, 200) + ")");
      ec_shade_host(host);
      for (int t = 0; t < 3; ++t) ec_tick(0);
      pix[host] = ec_framebuffer()[0];
    }
    ec_shade_host(0);
    ok(pix[0] == 1 + 90 % 14 && pix[1] == pix[0], "turn counter in the game: spin(1.0) takes all 90 turns in the game, whatever draws the shader (" + std::to_string(pix[0]) + ", " + std::to_string(pix[1]) + ", want " + std::to_string(1 + 90 % 14) + ")");
  }

  // ---- the work of one picture counts the calls that still show, not the ones of the tick before ----
  {
    // about 7,900 steps a pixel; calls shifted by a row each, so every call keeps one row showing and all of them count
    const std::string heavy =
        "@shader\nfn s(x: f32, y: f32) -> i64 {\n"
        "    let mut n: f32 = 0.0;\n"
        "    for (let mut i: i64 = 0; i < 540; i += 1) { n += sin(x * 0.01 * (i as f32)) * cos(y * 0.01 + (i as f32)); }\n"
        "    return 2 + (n as i64 & 7);\n}\n"
        "@on_tick fn tick() { for (let mut i: i64 = 0; i < CALLS; i += 1) { shade(0, i, 160, 144 - i, s); } }\n";
    auto with_calls = [&](int n) { std::string t = heavy; t.replace(t.find("CALLS"), 5, std::to_string(n)); return t; };
    ok(load(with_calls(4)) >= 0, "picture sum: 4 shifted calls load (got: " + diag().substr(0, 160) + ")");
    const int64_t cost = ec_shader_info(0, 4);
    ok(cost > 7000 && cost < 8100, "picture sum: a pixel costs about 7,900 steps by count (" + std::to_string(cost) + ")");
    ec_shade_limits();
    for (int t = 0; t < 3; ++t) { ec_tick(0); ok(ec_shade_limits() == 0, "picture sum: 4 shifted calls (about 690 ms) all fit, tick " + std::to_string(t + 1)); }
    ok(ec_shade_count() == 4, "picture sum: all 4 calls still show (" + std::to_string(ec_shade_count()) + ")");
    ok(load(with_calls(6)) >= 0, "picture sum: 6 shifted calls load");
    ec_shade_limits();
    ec_log_clear();
    ec_tick(0);
    ok((ec_shade_limits() & 1) == 1, "picture sum: 6 shifted calls (over 800 ms): a later one is drawn in 2 x 2");
    {
      const std::string lg(ec_log_ptr(), size_t(ec_log_len()));
      ok(lg.find("shader 's' (line ") != std::string::npos && lg.find("drawn in pixels of 2 x 2") != std::string::npos, "log: the 2 x 2 is said in the cart's log, with the shader's name and line (got: " + lg.substr(0, 160) + ")");
    }
    ec_shade_limits();
    ec_tick(0);
    ok((ec_shade_limits() & 1) == 1, "picture sum: ... also in the second tick (the calls of the tick before do not count twice)");
    // 8 calls: four fit, two are drawn in 2 x 2 and the next is left out, in one picture: the log says each of the two once
    ok(load(with_calls(8)) >= 0, "picture sum: 8 shifted calls load");
    ec_shade_limits();
    ec_log_clear();
    for (int t = 0; t < 3; ++t) ec_tick(0);
    {
      const std::string lg(ec_log_ptr(), size_t(ec_log_len()));
      auto times = [&](const char* w) { int n = 0; for (size_t at = 0; (at = lg.find(w, at)) != std::string::npos; ++at) ++n; return n; };
      ok((ec_shade_limits() & 3) == 3, "picture sum: 8 shifted calls: some are drawn in 2 x 2 and some left out");
      ok(times("drawn in pixels of 2 x 2") == 1 && times("left out: the pictures of this tick") == 1,
         "log: a cart with a call in 2 x 2 and a call left out is told both, each once in 3 ticks (2 x 2: " + std::to_string(times("drawn in pixels of 2 x 2")) + ", left out: " + std::to_string(times("left out: the pictures of this tick")) + ")");
    }
  }

  // ---- the examples of the new words ----
  {
    auto slurp = [&](const char* rel, std::string& out) {
      FILE* f = std::fopen((std::string(kRepo) + "/" + rel).c_str(), "rb");
      if (!f) return false;
      char b[4096]; size_t n;
      while ((n = std::fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
      std::fclose(f);
      return true;
    };
    std::string m, mi;
    ok(slurp("console/examples/shaders/mandel.ember", m) && load(m) >= 0, "example mandel.ember loads (got: " + diag().substr(0, 160) + ")");
    ok(ec_shader_info(0, 8) == 1, "example mandel.ember: its 600-turn loop is counted while it runs");
    const uint32_t h1 = run_ticks(m, 2, 1), h2 = run_ticks(m, 2, 0);
    ok(h1 == h2 && h1 != 0, "example mandel.ember: the same picture on the JIT and on the interpreter");
    int colours = 0;
    { std::set<int> seen(ec_framebuffer(), ec_framebuffer() + 23040); colours = int(seen.size()); }
    ok(colours >= 8, "example mandel.ember: the picture has many colours (" + std::to_string(colours) + ")");
    ok(slurp("console/examples/shaders/mist.ember", mi) && load(mi) >= 0, "example mist.ember loads (got: " + diag().substr(0, 160) + ")");
    ok(ec_shader_info(0, 6) == 2 && ec_shader_info(0, 7) == 2, "example mist.ember: pixels of 2 x 2");
  }

  // ---- noise and hashes made of whole numbers (plan 10.4): the processor's picture is the C++ twin's, and 4,096 values are pinned ----
  {
    namespace nz = ember::console::nz;
    uint64_t pin = 1469598103934665603ull;   // FNV-1a over 4,096 samples of every function
    auto eat = [&](uint32_t v) { for (int i = 0; i < 4; ++i) { pin ^= (v >> (8 * i)) & 255u; pin *= 1099511628211ull; } };
    auto bits = [](float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; };
    for (int i = 0; i < 4096; ++i) {
      const int a = (i * 37) % 211 - 100, b = (i * 91) % 199 - 99, c = (i * 53) % 61 - 30;
      const float x = float(a) * 0.173f, y = float(b) * 0.211f, z = float(c) * 0.19f;
      eat(bits(nz::noise2(x, y))); eat(bits(nz::noise3(x, y, z))); eat(bits(nz::perlin2(x, y))); eat(bits(nz::perlin3(x, y, z)));
      eat(bits(nz::layers(4, 0, x, y, z))); eat(nz::hh(a, b) >> 16); eat(nz::hh3(a, b, c) >> 16);
      eat(uint32_t(nz::hills(uint32_t(i), i % 9, a * 977, b * 1013))); eat(uint32_t(nz::hills3(uint32_t(i), i % 9, a * 977, c * 31, b * 1013)));
    }
    char want[40];
    std::snprintf(want, sizeof want, "%016llx", (unsigned long long)pin);
    ok(std::string(want) == kNoisePin, std::string("noise: 4,096 values equal the pinned ones (now ") + want + ")");
    // control: the same samples with one constant of the hash changed must not give the pinned number
    uint64_t other = 1469598103934665603ull;
    for (int i = 0; i < 4096; ++i) {
      const int a = (i * 37) % 211 - 100, b = (i * 91) % 199 - 99;
      uint32_t h = uint32_t(a) * 0x9E3779B3u ^ uint32_t(b) * 0x85EBCA77u;   // 0x...B3, not 0x...B1
      h = (h ^ (h >> 15)) * 0x2C1B3C6Du; h ^= h >> 13;
      for (int k = 0; k < 4; ++k) { other ^= ((h >> 16) >> (8 * k)) & 255u; other *= 1099511628211ull; }
    }
    uint64_t same = 1469598103934665603ull;
    for (int i = 0; i < 4096; ++i) {
      const int a = (i * 37) % 211 - 100, b = (i * 91) % 199 - 99;
      const uint32_t h = nz::hh(a, b) >> 16;
      for (int k = 0; k < 4; ++k) { same ^= (h >> (8 * k)) & 255u; same *= 1099511628211ull; }
    }
    ok(other != same, "noise: control: another constant gives other hashes");
    // the range
    float lo = 9, hi = -9, plo = 9, phi = -9;
    for (int i = 0; i < 4096; ++i) {
      const float x = float(i % 64) * 0.37f - 11.0f, y = float(i / 64) * 0.41f - 12.0f;
      lo = std::min(lo, nz::noise2(x, y)); hi = std::max(hi, nz::noise2(x, y)); plo = std::min(plo, nz::perlin2(x, y)); phi = std::max(phi, nz::perlin2(x, y));
    }
    ok(lo >= 0.0f && hi < 1.0f && hi - lo > 0.8f, "noise: value noise stays in 0 to 1 and uses the range (" + std::to_string(lo) + " to " + std::to_string(hi) + ")");
    ok(plo >= 0.0f && phi <= 1.0f && phi - plo > 0.5f, "noise: gradient noise stays in 0 to 1 (" + std::to_string(plo) + " to " + std::to_string(phi) + ")");
    // the cart: the CPU version through the natives equals the twin's direct values, pixel for pixel
    std::string src;
    {
      FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/noise.ember").c_str(), "rb");
      ok(f != nullptr, "noise.ember is readable");
      if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    }
    ok(load(src) >= 0, "noise: the cart loads (got: " + diag().substr(0, 200) + ")");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    int diff = 0;
    const float t = 0.37f;
    for (int py = 0; py < 143; ++py)
      for (int px = 0; px < 160; ++px) {
        const float x = float(px), y = float(py);
        const float a = nz::noise2(x * 0.07f + t, y * 0.05f), b = nz::perlin3(x * 0.06f, y * 0.08f - t, t * 0.3f), c = nz::layers(4, 1, x * 0.03f, y * 0.03f, t), d = nz::layers(3, 2, x * 0.045f, y * 0.045f, 0.0f);
        const int64_t h = int64_t(nz::hh3(px, py, 0) >> 16) % 97;
        int want_idx;
        if (h == 0) want_idx = 15;
        else {
          const float e = nz::noise3(x * 0.5f, y * 0.5f, t);
          const int64_t v = int64_t(a * 3.0f + b * 3.0f + c * 3.0f + d * 3.0f + e * 2.0f) % 14;
          want_idx = int(1 + v);
        }
        if (fb[py * 160 + px] != want_idx) { ++diff; if (diff < 6) std::fprintf(stderr, "note: pixel %d,%d got %d want %d (a %f b %f c %f d %f)\n", px, py, fb[py * 160 + px], want_idx, a, b, c, d); }
      }
    ok(diff == 0, "noise: the cart's CPU picture is the twin's in every pixel (" + std::to_string(diff) + " of 22880 differ)");
    // the same words in the game (tick): the bottom row
    ok(fb[143 * 160 + 0] == 1 + int(nz::hh(3, 5) >> 16) % 14, "noise: hash in the game equals the twin");
    ok(fb[143 * 160 + 1] == 1 + int(nz::noise2(1.5f, 2.25f) * 14.0f), "noise: noise in the game equals the twin");
    ok(fb[143 * 160 + 2] == 1 + int(nz::perlin3(0.3f, 1.7f, 2.9f) * 14.0f), "noise: perlin in the game equals the twin");
    ok(fb[143 * 160 + 3] == 1 + int(nz::layers(4, 1, 0.7f, 1.3f, 2.1f) * 14.0f), "noise: layers in the game equals the twin");
    ok(fb[143 * 160 + 4] == 1 + nz::hills(7, 4, 1234, 5678) / 4682, "noise: hills in the game equals the twin");
    ok(fb[143 * 160 + 5] == 1 + nz::hills3(3, 3, 100, 20, 300) / 4682, "noise: hills3 in the game equals the twin (seed * 32 + size inside)");
    // the messages
    const char* bads[][2] = {{"let a: f32 = noise(x);", "`noise` takes a place: `noise(x, y)` or `noise(x, y, z)`"},
                             {"let a: f32 = perlin(x, y, 1.0, 2.0);", "`perlin` takes a place: `perlin(x, y)` or `perlin(x, y, z)`"},
                             {"let a: i64 = hash(x as i64);", "`hash` takes two or three whole numbers"},
                             {"let a: f32 = layers(9, noise(x, y));", "`layers` takes a number from 1 to 6 and `noise(...)` or `perlin(...)`"},
                             {"let a: f32 = layers(2, x);", "`layers` takes a number from 1 to 6 and `noise(...)` or `perlin(...)`"}};
    for (const auto& b : bads) {
      const std::string cart = std::string("@shader\nfn s(x: f32, y: f32) -> i64 {\n    ") + b[0] + "\n    return 3;\n}\n@on_tick fn tick() { shade(s); }\n";
      ok(load(cart) < 0 && diag_is(3, b[1]), std::string("noise: `") + b[0] + "` says '" + b[1] + "' on line 3 (got: " + diag().substr(0, 140) + ")");
    }
    // the cart's own function of the same name wins
    ok(load("fn hash(a: i64, b: i64) -> i64 { return 3; }\n@shader\nfn s(x: f32, y: f32) -> i64 { return hash(1, 2); }\n@on_tick fn tick() { shade(s); }\n") >= 0, "noise: a cart's own `hash` keeps its meaning");
    ec_tick(0);
    ok(ec_framebuffer()[0] == 3, "noise: ... and the picture shows it");
  }

  // ---- bits and low_bit (plan 10.6) ----
  {
    std::string src;
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/bits.ember").c_str(), "rb");
    ok(f != nullptr, "bits.ember is readable");
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(load(src) >= 0, "bits: the cart loads (got: " + diag().substr(0, 200) + ")");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    int diff = 0;
    auto w32 = [](int64_t v) { return int64_t(int32_t(uint32_t(uint64_t(v)))); };
    for (int py = 0; py < 144; ++py)
      for (int px = 0; px < 160; ++px) {
        const int64_t h = int64_t(ember::console::nz::hh(px, py) >> 16);
        const int64_t m = w32(w32(h * 65537) + w32(int64_t(px & 1) << 31));
        const int64_t a = __builtin_popcount(uint32_t(m)) % 8;
        const int64_t base = py % 5 == 0 ? 0 : 1;
        const int64_t v = w32(w32(m * base) << (px % 7));
        const int64_t b = (v == 0 ? -1 : __builtin_ctz(uint32_t(v))) + 1;
        if (fb[py * 160 + px] != 1 + (a * 2 + b) % 14) ++diff;
      }
    ok(diff == 0, "bits: the CPU picture equals the count made by the compiler's own popcount and ctz (" + std::to_string(diff) + " of 23040 differ)");
    ok(load("@shader\nfn s(x: f32, y: f32) -> i64 { return 1 + bits(0) + low_bit(0) + 1; }\n@on_tick fn tick() { shade(s); }\n") >= 0, "bits: bits(0) and low_bit(0) load");
    ec_tick(0);
    ok(ec_framebuffer()[0] == 1 + 0 + (-1) + 1, "bits: bits(0) is 0 and low_bit(0) is -1");
  }

  // ---- sget (plan 10.3): a pixel of a sprite, in the game and in a shader, the same as the pixel `spr` draws ----
  {
    const std::string arts =
        "fn art() {\n"
        "  sprite(r\"\"\"\n    ..dd..\n    .dccd.\n    dceecd\n    .dccd.\n    ..dd..\n  \"\"\", 0);\n"
        "  sprite(r\"\"\"\n    12345678\n    9abcdef0\n    ........\n    f.e.d.c.\n  \"\"\", 1);\n"
        "  sprite(\"1\", 2);\n"
        "  sprite(r\"\"\"\n    ................................\n    ...............................7\n    0123456789abcdef0123456789abcdef\n  \"\"\", 3);\n"
        "}\n"
        "@entry fn boot() -> i64 { art(); return 1; }\n";
    // the reference: the game draws the sprites with spr at y = 0 and, at y = 40, the same pixels one by one from sget
    const std::string game = arts +
        "@on_tick fn tick() {\n  cls(0);\n"
        "  for (let mut i: i64 = 0; i < 4; i += 1) {\n"
        "    spr(i, 32 * i, 0, 0);\n"
        "    for (let mut y: i64 = 0; y < 32; y += 1) { for (let mut x: i64 = 0; x < 32; x += 1) { let c: i64 = sget(i, x, y); if (c >= 0) { pset(32 * i + x, 40 + y, c); } } }\n"
        "  }\n}\n";
    ok(load(game) >= 0, "sget: the game's cart loads (got: " + diag().substr(0, 200) + ")");
    ec_tick(0);
    std::vector<uint8_t> ref(ec_framebuffer(), ec_framebuffer() + 160 * 144);
    int drawn = 0, differ = 0;
    for (int y = 0; y < 32; ++y) for (int x = 0; x < 128; ++x) { drawn += ref[size_t(y) * 160 + x] != 0; differ += ref[size_t(y) * 160 + x] != ref[size_t(40 + y) * 160 + x]; }
    ok(drawn > 40 && differ == 0, "sget: in the game, every pixel of every sprite is the one spr draws (" + std::to_string(drawn) + " drawn, " + std::to_string(differ) + " differ)");
    // outside: empty slot, a bad id, outside the sprite's own size
    ok(load(arts + "global r: i64 = 0;\n@on_tick fn tick() { cls(0); r = (sget(9, 0, 0) == -1 ? 1 : 0) + (sget(64, 0, 0) == -1 ? 2 : 0) + (sget(0 - 1, 0, 0) == -1 ? 4 : 0) + (sget(0, 6, 0) == -1 ? 8 : 0) + (sget(0, 0, 5) == -1 ? 16 : 0) + (sget(0, 0 - 1, 1) == -1 ? 32 : 0) + (sget(0, 2, 0) == 13 ? 64 : 0) + (sget(0, 0, 0) == -1 ? 128 : 0); pset(0, 0, r & 15); pset(1, 0, r >> 4); }\n") >= 0, "sget: the outside cart loads");
    ec_tick(0);
    ok(ec_framebuffer()[0] == 15 && ec_framebuffer()[1] == 15, "sget: clear, outside the size, an empty slot and a bad id are -1 (got " + std::to_string(ec_framebuffer()[0]) + ", " + std::to_string(ec_framebuffer()[1]) + ")");
    // the shader: the same pixels, drawn by sget in each pixel, on the processor
    const std::string shd = arts +
        "@shader fn s(x: f32, y: f32) -> i64 {\n  let xi: i64 = x as i64;\n  let yi: i64 = y as i64;\n  if (yi >= 32 || xi >= 128) { return 0 - 1; }\n  return sget(xi / 32, xi % 32, yi);\n}\n"
        "@on_tick fn tick() { cls(0); shade(s); }\n";
    ok(load(shd) >= 0, "sget: the shader cart loads (got: " + diag().substr(0, 200) + ")");
    ok(ec_shader_array_count(0) == 1 && ec_shader_array_len(0, 0) == 65536, "sget: the sheet is one array of 65,536 bytes for the host");
    ec_tick(0);
    int sdiff = 0;
    for (int y = 0; y < 32; ++y) for (int x = 0; x < 128; ++x) sdiff += ec_framebuffer()[size_t(y) * 160 + x] != ref[size_t(y) * 160 + x];
    ok(sdiff == 0, "sget: a shader's pixels are the ones spr draws (" + std::to_string(sdiff) + " differ)");
    // the sheet the host reads is the sprites: every byte, 255 where clear or outside; a changed sprite changes it
    const uint8_t* sh = ec_shader_array_data(0, 0);
    ok(sh && sh[0 * 1024 + 2] == 13 && sh[0 * 1024 + 5] == 255 && sh[0 * 1024 + 6] == 255 && sh[1 * 1024 + 32 * 1 + 7] == 0 && sh[1 * 1024 + 32 * 2] == 255 && sh[9 * 1024] == 255 && sh[3 * 1024 + 32 * 2 + 31] == 15 && sh[3 * 1024 + 32 + 31] == 7,
       "sget: the bytes the host reads are the sprites' own (255 clear)");
  }
  // ---- whole-number division by zero (plan 10.13): 0 on the processor as on the chip, the pixel goes on ----
  {
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/zero_div.ember").c_str(), "rb");
    std::string src;
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(!src.empty() && load(src) >= 0, "zero_div: the cart loads (got: " + diag().substr(0, 200) + ")");
    ec_log_clear();
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    auto cdiv = [](int64_t a, int64_t b) { return b == 0 ? int64_t(0) : a / b; };
    auto cmod = [](int64_t a, int64_t b) { return b == 0 ? int64_t(0) : a % b; };
    int bad = 0, zeros = 0;
    for (int y = 0; y < 144; ++y)
      for (int x = 0; x < 160; ++x) {
        const int64_t d = x % 5 - 2, a0 = 100 + y;
        int64_t a = cdiv(a0, d);
        const int64_t q = cdiv(a0, d), r = cmod(a0, d), m = cmod(7 + x, y % 3);
        a = cmod(a, d + 3);
        zeros += d == 0 || y % 3 == 0;
        const int64_t want = (q * 6 + r * 3 + a + m * 2) & 15;
        if (fb[size_t(y) * 160 + x] != want) ++bad;
      }
    ok(bad == 0 && zeros > 5000, "zero_div: every pixel is what 0 for a zero divisor gives, none stopped (" + std::to_string(bad) + " differ)");
    ok(std::string(ec_log_ptr(), size_t(ec_log_len())).find("stopped") == std::string::npos, "zero_div: the log does not say a pixel stopped");
  }
  // ---- switch in a shader (plan 10.3): the language's own switch, written as an if chain ----
  {
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/switch_pick.ember").c_str(), "rb");
    std::string src;
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(!src.empty() && load(src) >= 0, "switch: the cart loads (got: " + diag().substr(0, 200) + ")");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    auto pick = [](int64_t v) -> int64_t {
      int64_t r = 0;
      if (v == 0 || v == 1) r = 10;
      else if (v == 2 || v == 3) r = 20;
      else if (v >= 5 && v <= 7) r = v == 6 ? 66 : 50 + v;
      else if (v == -1) return 77;
      else r = 99;   // `default`, written in the middle of the switch
      return r + 1;
    };
    auto loopy = [](int64_t w) -> int64_t {
      int64_t s = 0;
      for (int64_t i = 0; i < 6; ++i) {
        const int64_t m = (w + i) % 4;
        if (m == 0) continue;   // the loop's own `continue`, written inside the switch
        s += m == 1 ? 1 : 10;
        s += 100;
      }
      return s;
    };
    int bad = 0;
    std::set<int> seen;
    for (int y = 0; y < 144; ++y)
      for (int x = 0; x < 160; ++x) {
        const int64_t v = (x / 10) % 11 - 2, w = y / 12;
        const int64_t k5 = (x / 10) % 5, kind = k5 == 1 ? 5 : (k5 == 2 || k5 == 3 ? 6 : 7);
        const int64_t want = (pick(v) + loopy(w) / 7 + (v > 3 ? 3 : 1) * 2 + kind) & 15;
        seen.insert(int(want));
        if (fb[size_t(y) * 160 + x] != want) ++bad;
      }
    ok(bad == 0 && seen.size() > 6, "switch: every pixel is what the language's switch gives (" + std::to_string(bad) + " differ, " + std::to_string(seen.size()) + " colours)");
    // the chip's text: no `switch` keyword (an if chain), the default and the empty labels written once each
    const std::string gl(ec_shader_glsl(0), size_t(ec_shader_glsl_len(0)));
    ok(gl.find("switch") == std::string::npos && gl.find("e_Sg0") != std::string::npos, "switch: the chip's text is an if chain");
    // a switch inside a loop: `continue` in a case must reach the loop, `break` must not leave it
    ok(load("@shader fn s(x: f32, y: f32) -> i64 { let mut n: i64 = 0; for (let mut i: i64 = 0; i < 8; i += 1) { switch (i) { case 3: continue; case 6: break; default: n += 1; break; } n += 20; } return n % 16; }\n@on_tick fn tick() { shade(s); }\n") >= 0, "switch: the loop cart loads (got: " + diag().substr(0, 160) + ")");
    ec_tick(0);
    ok(ec_framebuffer()[0] == (6 * 21 + 20) % 16, "switch: `continue` in a case goes on with the loop, `break` leaves only the switch (got " + std::to_string(ec_framebuffer()[0]) + ", want 2)");
    // a loop with a `break` inside a case counts its turns as it runs, like a loop anywhere else (it was charged in full, and a loop of 600 turns was refused)
    {
      std::string sl;
      if (FILE* f2 = std::fopen((std::string(kRepo) + "/console/tests/shaders/switch_loop.ember").c_str(), "rb")) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f2)) > 0) sl.append(b, n); std::fclose(f2); }
      ok(!sl.empty() && load(sl) >= 0, "switch: a loop of 600 turns with a `break`, inside a case, loads (got: " + diag().substr(0, 200) + ")");
      ok(ec_shader_info(0, 8) == 1, "switch: ... and its turns are counted while it runs");
    }
  }
  // ---- what the game names and what the console names are never one name in the chip's text ----
  {
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/names.ember").c_str(), "rb");
    std::string src;
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(!src.empty() && load(src) >= 0, "names: the cart loads (got: " + diag().substr(0, 200) + ")");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    int bad = 0;
    for (int64_t y = 0; y < 144; ++y)
      for (int64_t x = 0; x < 160; ++x) {
        const int64_t sum = (x * 3 + 1) + (y * 5 + 2) + (x % 5 - x % 3) + (y + 9) + y * 2 + (x + 1) + (y + 2) * 2 + ((x + y) & 7) + (y % 7 + 4);
        const int64_t want = (sum + 12 + 5 + 2 + x / 3 + y % 7 * 3 + ((x & 1) ? 6 : 0) + 3 + 2 + 1 + (x & 15) * 7 % 16 + (y & 15) * (y & 15) % 11) & 15;
        if (fb[size_t(y) * 160 + size_t(x)] != want) ++bad;
      }
    ok(bad == 0, "names: every pixel on the processor is what the functions give (" + std::to_string(bad) + " differ)");
    // the functions and the globals of the text: each (name, types of its parameters) is there once
    auto twice = [](const std::string& g) {
      std::set<std::string> seen;
      std::string dup;
      const std::regex fn("(?:int|uint|float|bool|vec2|vec3|ivec2|ivec3|uvec2|void|VHit|S_\\w+) (\\w+)\\(([^()]*)\\)\\s*\\{");
      for (std::sregex_iterator it(g.begin(), g.end(), fn), end; it != end; ++it) {
        std::string key = (*it)[1].str() + "(", a = (*it)[2].str();
        for (size_t i = 0; i < a.size();) { const size_t e = std::min(a.find(',', i), a.size()); const std::string one = a.substr(i, e - i); key += one.substr(0, one.rfind(' ')) + ","; i = e + 1; }
        if (!seen.insert(key).second) dup += (*it)[1].str() + " ";
      }
      std::set<std::string> names;
      for (const std::string& k : seen) names.insert(k.substr(0, k.find('(')));
      const std::regex un("uniform (?:highp |lowp )?\\w+ (\\w+)");
      for (std::sregex_iterator it(g.begin(), g.end(), un), end; it != end; ++it) if (!names.insert((*it)[1].str()).second) dup += (*it)[1].str() + " ";
      if (g.find("__") != std::string::npos) dup += "(two underscores) ";
      return dup;
    };
    const std::string gl(ec_shader_glsl(0), size_t(ec_shader_glsl_len(0)));
    ok(twice(gl).empty(), "names: no function and no global of the text is there twice (" + twice(gl) + ")");
    // control: the same text without the marks: the names that met are there twice again
    const std::string old = std::regex_replace(gl, std::regex("_?x[0-9a-f]{8}\\b"), "");
    ok(twice(old).find("e_imod") != std::string::npos && twice(old).find("e_mixed") != std::string::npos && twice(old).find("e_a_ub") != std::string::npos, "control: without the marks the same look finds functions twice (" + twice(old) + ")");
    ok(ec_shader_array_count(0) == 2 && std::string(ec_shader_array_name(0, 0)) != std::string(ec_shader_array_name(0, 1)), "names: two arrays, two samplers");
    // a local beside the field of a global: each has a name of its own; names that meet nothing have no mark
    ok(gl.find("e_hero_x_x") != std::string::npos && gl.find("e_hero_y;") != std::string::npos && gl.find("e_bits_on;") != std::string::npos, "names: `hero_x` and `hero.x` are told apart, `hero.y` and `bits_on` stay as they are");
  }
  // ---- noise at a place that is no place: an endless number, one that is not a number ----
  {
    namespace nz = ember::console::nz;
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN(), far = 1073741824.0f;
    bool in = true;
    for (float a : {inf, -inf, nan}) for (float b : {0.5f, inf, nan, -7.25f})
      for (float v : {nz::noise2(a, b), nz::noise2(b, a), nz::noise3(a, b, 1.5f), nz::perlin2(a, b), nz::perlin3(b, a, a), nz::layers(4, 3, a, b, a)}) in = in && v >= 0.0f && v <= 1.0f;
    ok(in, "noise: an endless number and one that is not a number give a value from 0 to 1");
    ok(nz::noise2(inf, 0.5f) == nz::noise2(far, 0.5f) && nz::noise2(-inf, 0.5f) == nz::noise2(-far, 0.5f) && nz::noise2(nan, 0.5f) == nz::noise2(-far, 0.5f), "noise: and it is the value of the farthest place (the lowest for what is not a number, as a chip's clamp has it), on every machine");
    ok(std::isnan(inf - std::floor(inf)), "control: what stands past the whole number of an endless one is not a number, so it cannot be made a whole one as it is");
  }
  // ---- what the words of the walks remember does not go over into the next game ----
  // (A cart cannot call these words, `__vox_hi` and its like: the test takes them from the table the core itself gives to a cart with a shader, and calls them between two ticks.)
  {
    std::unordered_map<std::string, ember::NativeSig> words;
    ember::console::register_shader_natives(words);
    const auto at = [&](const char* n) { const auto it = words.find(n); ok(it != words.end() && it->second.fn_ptr, std::string("walk words: the core has ") + n); return it == words.end() ? nullptr : it->second.fn_ptr; };
    using Whole = int64_t (*)(int64_t); using Part = float (*)(int64_t); using One = float (*)(float); using Two = float (*)(float, float); using Three = float (*)(float, float, float); using Walk = int64_t (*)(float);
    const Whole hi = reinterpret_cast<Whole>(at("__vox_hi"));
    const Part h_ = reinterpret_cast<Part>(at("__vox_h")), dirc = reinterpret_cast<Part>(at("__vox_dirc")), l_ = reinterpret_cast<Part>(at("__vox_l"));
    const One clear = reinterpret_cast<One>(at("__vox_clear"));
    const Two uv = reinterpret_cast<Two>(at("__vox_uv"));
    const Three from = reinterpret_cast<Three>(at("__vox_from")), dir = reinterpret_cast<Three>(at("__vox_dir")), cfrom = reinterpret_cast<Three>(at("__vox_cfrom")), cdir = reinterpret_cast<Three>(at("__vox_cdir"));
    const Walk walk = reinterpret_cast<Walk>(at("__vox_walk"));
    const bool all = hi && h_ && dirc && l_ && clear && uv && from && dir && cfrom && cdir && walk;
    const auto seen = [&]() {   // everything they give, in one number
      int64_t v = 7;
      const auto add = [&](int64_t x) { v = (v * 1000003 + x) & 1099511627775; };
      for (int64_t i = 0; i < 9; ++i) add(hi(i));
      for (int64_t i = 3; i < 13; ++i) add(int64_t(h_(i) * 1000.0f));
      for (int64_t i = 0; i < 3; ++i) add(int64_t(dirc(i) * 1000.0f) + int64_t(l_(i) * 1000.0f));
      add(int64_t(clear(9.0f) * 1000.0f));
      return int32_t(v & 1073741823);
    };
    const char* const kWalks = R"EMB(
@shader fn s(x: f32, y: f32) -> i64 { return 1; }
@on_tick fn tick() {
    cls(1); shade(s);
    if (frame() == 1) {
        vox_new(32, 32, 32); vox_block(1, 0, 0, 0); vox_box(at(0, 0, 0), at(31, 9, 31), 1, -1); vox_relight();
        vox_cam(16 * 256, 14 * 256, 16 * 256); vox_look(300, -400, 24, 0); vox_view();
    }
    if (frame() == 4) { vox_endless(5); save(3, thing_put(3, 1, 20, 1, 0, 0, 0, 0)); }
    if (frame() > 4 && load(3) == 0) { vox_cam(0, 40 * 256, 0); save(3, thing_put(3, 1, 20, 1, 0, 0, 0, 0)); thing_put(3, 2, 20, 1, 0, 0, 0, 0); }
}
@land fn make(x0: i64, z0: i64) { vox_box(at(x0, 0, z0), at(x0 + 15, 9, z0 + 15), 1, -1); }
)EMB";
    int32_t got[2][3] = {};
    for (int game = 0; game < 2 && all; ++game) {
      ok(load(kWalks) >= 0, "walk words: the cart loads (got: " + diag().substr(0, 200) + ")");
      for (int i = 1; i < 4; ++i) ec_saves()[i] = 0;
      for (int t = 0; t < 400 && ec_saves()[3] == 0; ++t) {
        ec_tick(0);
        if (t == 0) got[game][0] = seen();   // the world stands, and nobody has walked through it yet
        if (t == 1) {
          from(16.0f, 14.0f, 16.0f); dir(0.1f, -0.9f, 0.3f); walk(40.0f); uv(0.3f, 0.6f);
          cfrom(3.0f, 20.0f, 3.0f); cdir(0.0f, -1.0f, 0.0f);
          got[game][1] = seen();
        }
      }
      got[game][2] = ec_saves()[3];
    }
    ok(got[0][0] == got[1][0] && got[0][0] != 0, "walk words: what a game finds in them at its start is the same after another game (" + std::to_string(got[0][0]) + ", " + std::to_string(got[1][0]) + ")");
    ok(got[0][1] != got[0][0] && got[0][1] == got[1][1], "control: the game itself leaves something else there");
    ok(got[0][2] > 0 && got[0][2] == got[1][2], "the numbers of the things begin again with each game (" + std::to_string(got[0][2]) + ", " + std::to_string(got[1][2]) + ")");
  }
  // ---- a global array that has the sprite sheet's own name, read with sget in the same shader ----
  {
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/sheet_clash.ember").c_str(), "rb");
    std::string src;
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(!src.empty() && load(src) >= 0, "sget clash: the cart loads (got: " + diag().substr(0, 200) + ")");
    ec_tick(0);
    ok(ec_shader_array_count(0) == 2 && std::string(ec_shader_array_name(0, 0)) != std::string(ec_shader_array_name(0, 1)), "sget clash: two arrays with two sampler names");
    const uint8_t* fb = ec_framebuffer();
    int bad = 0;
    const int sprite[4][4] = {{1, -1, 2, -1}, {-1, 3, -1, 4}, {5, -1, 6, -1}, {-1, 7, -1, 8}};
    for (int y = 0; y < 144; ++y)
      for (int x = 0; x < 160; ++x) {
        const int c = sprite[y & 3][x & 3];
        const int want = c >= 0 ? c : int(9 + ((x & 15) * 3 % 16) % 6);
        if (fb[size_t(y) * 160 + x] != want) ++bad;
      }
    ok(bad == 0, "sget clash: the sprite's pixels and the global array's cells are both read right (" + std::to_string(bad) + " differ)");
  }
  // ---- vox_top (plan 10.3) ----
  {
    std::string src;
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/vox_top.ember").c_str(), "rb");
    ok(f != nullptr, "vox_top.ember is readable");
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(load(src) >= 0, "vox_top: the cart loads (got: " + diag().substr(0, 200) + ")");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    // the floor's top is y 3, the tower in columns 14 to 16 reaches y 9 (the colour is 1 + (top + 1) % 14); the world is 32 wide: 4 pixels a column
    ok(fb[8 * 160 + 8] == 1 + (3 + 1) % 14, "vox_top: a floor column is 3 (colour " + std::to_string(fb[8 * 160 + 8]) + ")");
    ok(fb[(14 * 4 + 1) * 160 + 14 * 4 + 1] == 1 + (9 + 1) % 14, "vox_top: the tower's column is 9 (colour " + std::to_string(fb[(14 * 4 + 1) * 160 + 14 * 4 + 1]) + ")");
    ok(fb[(14 * 4 + 1) * 160 + 17 * 4 + 1] == 1 + (3 + 1) % 14, "vox_top: the column beside the tower is 3");
    ok(fb[50 * 160 + 150] == 1, "vox_top: a column outside the world (x 37) is -1 in the shader (colour " + std::to_string(fb[50 * 160 + 150]) + ")");
    ok(fb[0] == 1 + (9 + 1) % 14 && fb[1] == 1 + (3 + 1) % 14 && fb[2] == 1 && fb[3] == 1, "vox_top: the game asks the same (tower 9, floor 3, outside -1, negative -1)");
  }

  // ---- a shader that reads the picture in a cart that never clears it (J5): a warning that says what happens and what to write ----
  {
    auto warn_of = [&](const std::string& src) { const int rc = load(src); (void)rc; const std::string d = diag(); return d.find("warn\t") != std::string::npos && d.find("stands still") != std::string::npos; };
    const std::string base =
        "@shader\n"
        "fn glow(x: f32, y: f32) -> i64 {\n"
        "    let old: i64 = pget(x as i64, y as i64);\n"
        "    return old > 0 ? old - 1 : 8;\n"
        "}\n";
    ok(warn_of(base + "@on_tick fn tick() { shade(glow); }\n"), "lingering glow: a shader that reads the picture, in a cart without cls, is warned about");
    ok(!warn_of(base + "@on_tick fn tick() { cls(0); shade(glow); }\n"), "lingering glow control: with a cls there is no warning");
    // A shader that returns -1 itself in a cart that never clears it piles up to 8 calls: warn at build time as for pget, and stay quiet when cls is called.
    // A shader that reads pget AND returns -1 emits only the pget warning (not two redundant lines).
    const std::string leave =
        "@shader\n"
        "fn cutout(x: f32, y: f32) -> i64 {\n"
        "    return x > 80.0 ? -1 : 7;\n"
        "}\n";
    ok(warn_of(leave + "@on_tick fn tick() { shade(cutout); }\n") && diag().find("leave a pixel") != std::string::npos,
       "leave without cls: a shader returning -1, in a cart without cls, is warned about");
    ok(!warn_of(leave + "@on_tick fn tick() { cls(0); shade(cutout); }\n"),
       "leave with cls control: with a cls there is no warning");
    {
      const std::string both =
          "@shader\n"
          "fn glow_cut(x: f32, y: f32) -> i64 {\n"
          "    return pget(x as i64, y as i64) > 0 ? -1 : 7;\n"
          "}\n"
          "@on_tick fn tick() { shade(glow_cut); }\n";
      ok(warn_of(both) && diag().find("pget") != std::string::npos && diag().find("leave a pixel") == std::string::npos,
         "leave+pget without cls: emits only the pget warning");
    }
    {
      // A grid shader returning -1 is just a cell value, never a pixel left on the picture: no warning.
      const std::string grid_neg =
          "@grid(16, 16) @shader\n"
          "fn step(x: i64, y: i64) -> i64 {\n"
          "    return x > 8 ? -1 : 7;\n"
          "}\n"
          "@on_tick fn tick() { fill(step); }\n";
      ok(load(grid_neg) >= 0, "grid shader returning -1 without cls: loads (got: " + diag().substr(0, 140) + ")");
      ok(!warn_of(grid_neg), "grid shader returning -1 without cls: no warning");
    }
  }

  // ---- a pixel that stops on the processor says why: a division by zero is the cart's line (an index outside an array no longer stops it, J6), not a lack of a graphics chip ----
  {
    const std::string src =
        "global cells: u8[16];\n"
        "@shader\n"
        "fn s(x: f32, y: f32) -> i64 {\n"
        "    let i: i64 = x as i64; let d: u8 = (i - 16) as u8;\n"
        "    return cells[0] as i64 + (100 as u8 / d) as i64;\n"
        "}\n"
        "@on_tick fn tick() { shade(s); }\n";
    char tmpl[] = "/tmp/shader_core_stderr.XXXXXX";
    const int fd = mkstemp(tmpl);
    ok(fd >= 0, "stopped pixel: a file for stderr");
    std::string said;
    if (fd >= 0) {
      std::fflush(stderr);
      const int keep = dup(2);
      dup2(fd, 2);
      ok(load(src) >= 0, "stopped pixel: the cart loads");
      for (int i = 0; i < 60; ++i) {
        ec_tick(0);
        (void)ec_framebuffer();   // (the processor's picture is made when it is asked for)
      }
      std::fflush(stderr);
      dup2(keep, 2);
      close(keep);
      char b[2048]; ssize_t n;
      lseek(fd, 0, SEEK_SET);
      while ((n = read(fd, b, sizeof b)) > 0) said.append(b, size_t(n));
      close(fd);
      unlink(tmpl);
    }
    ok(said.find("stopped on the CPU at pixel 16,0 (line 5: ") != std::string::npos && said.find("division by zero") != std::string::npos,
       "stopped pixel: the log names the line and the reason (got: " + said.substr(0, 200) + ")");
    size_t lines = 0;
    for (size_t at = said.find("stopped on the CPU"); at != std::string::npos; at = said.find("stopped on the CPU", at + 1)) ++lines;
    ok(lines >= 1 && lines <= 16, "stopped pixel: sixty pictures of it put a few lines into the log, not sixty (" + std::to_string(lines) + ")");
  }

  // ---- a fill that stops on the processor says in the log that the rest of the grid is 0 (it gives up after eight stops in a row) ----
  {
    const std::string src =
        "@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return (100 as u8 / ((x - x) as u8)) as i64; }\n"
        "@shader fn v(x: f32, y: f32) -> i64 { return 1 + g[1, 1] % 7; }\n"
        "@on_tick fn tick() { fill(g); shade(v); }\n";
    char tmpl[] = "/tmp/shader_core_stderr.XXXXXX";
    const int fd = mkstemp(tmpl);
    ok(fd >= 0, "stopped fill: a file for stderr");
    std::string said;
    if (fd >= 0) {
      std::fflush(stderr);
      const int keep = dup(2);
      dup2(fd, 2);
      ok(load(src) >= 0, "stopped fill: the cart loads (got: " + diag().substr(0, 120) + ")");
      for (int i = 0; i < 3; ++i) { ec_tick(0); (void)ec_framebuffer(); }
      std::fflush(stderr);
      dup2(keep, 2);
      close(keep);
      char b[2048]; ssize_t n;
      lseek(fd, 0, SEEK_SET);
      while ((n = read(fd, b, sizeof b)) > 0) said.append(b, size_t(n));
      close(fd);
      unlink(tmpl);
    }
    ok(said.find("the rest of the grid is 0") != std::string::npos, "stopped fill: the log says the rest of the grid is 0 (got: " + said.substr(0, 300) + ")");
  }

  {   // a shader that asks the block world draws in an endless one as in a bounded one (the pictures themselves: shader_endless_test)
    auto drawn = [&](const char* make) {
      const std::string src = std::string(
          "@shader\n"
          "fn s(x: f32, y: f32) -> i64 {\n"
          "    let h: Hit = walk(vox, vox_pos(), vox_ray(x, y), 8.0);\n"
          "    return h.id > 0 ? 9 : 7;\n"
          "}\n"
          "@entry fn boot() -> i64 { ") + make + "; return 1; }\n"
          "@land fn land(x0: i64, z0: i64) { }\n"
          "@on_tick fn tick() { cls(5); vox_cam(2048, 2048, 2048); vox_look(0, 0, 28, 0); vox_view(); shade(s); }\n";
      if (load(src) < 0) return -1;
      ec_tick(0);
      const uint8_t* fb = reinterpret_cast<const uint8_t*>(ec_framebuffer());
      int n = 0;
      for (int i = 0; i < 160 * 144; ++i) n += fb[i] == 7;
      return n;
    };
    const int endless = drawn("vox_endless(3)"), bounded = drawn("vox_new(64, 32, 64)");
    ok(endless == 160 * 144, "endless world: a shader that asks vox draws every pixel (pixels: " + std::to_string(endless) + ")");
    ok(bounded == 160 * 144, "endless world, control: in a bounded world it draws every pixel (pixels: " + std::to_string(bounded) + ")");
  }

  // ---- before(), before_light(): the picture of the tick before (plan 10.11) ----
  {
    auto read_cart = [&](const char* rel) {
      std::string src;
      FILE* f = std::fopen((std::string(kRepo) + rel).c_str(), "rb");
      if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
      return src;
    };
    const std::string src = read_cart("/console/tests/shaders/last_drift.ember");
    ok(!src.empty() && load(src) >= 0, "before: the cart loads (got: " + diag().substr(0, 200) + ")");
    ok(ec_shade_each_tick() == 1, "before: the host is told to draw after every tick");
    ec_tick(0);
    ok(ec_framebuffer()[4 * 160 + 3] == 7 && ec_light_plane()[4 * 160 + 3] == 90, "before: tick 0 draws its seed");
    ok(ec_framebuffer()[10 * 160 + 10] == 0 && ec_light_plane()[10 * 160 + 10] == 0, "before: the first tick sees nothing (colour 0, light 0)");
    bool all = true;
    for (int n = 1; n <= 70; ++n) {
      ec_tick(0);
      const uint8_t* fb = ec_framebuffer();
      const uint8_t* lp = ec_light_plane();
      all = all && fb[4 * 160 + 3 + n] == 7 && lp[4 * 160 + 3 + n] == 90 && fb[4 * 160 + 2 + n] == 0 && lp[4 * 160 + 2 + n] == 0;
      if (n == 1) ok(fb[60 * 160 + 61] == 5, "before: what the game drew after the shader (the dot) is in the picture before");
    }
    ok(all, "before: a pixel moves one place a tick for 70 ticks (no 8-call stand-still)");
    const int epoch = ec_shade_epoch();
    ec_tick(0);
    ok(load(src) >= 0, "before: the cart loads again");
    ok(ec_shade_epoch() != epoch, "before: a load is a new epoch (a host forgets the picture before)");
    ec_tick(0);
    ok(ec_framebuffer()[4 * 160 + 3] == 7 && ec_framebuffer()[4 * 160 + 4] == 0 && ec_framebuffer()[60 * 160 + 61] == 0, "before: after a load the first tick sees nothing again");
    ec_tick(0);
    ec_tick(0);
    const int e2 = ec_shade_epoch();
    ec_reset();
    ok(ec_shade_epoch() != e2, "before: a reset is a new epoch");
    ec_tick(0);
    ok(ec_framebuffer()[4 * 160 + 3] == 7 && ec_framebuffer()[4 * 160 + 6] == 0, "before: after a reset the first tick sees nothing again");
    // the game cannot read it, and a cart that never reads it is not asked to draw every tick
    ok(load("@shader fn s(x: f32, y: f32) -> i64 { return 1; } @on_tick fn tick() { shade(s); }\n") >= 0 && ec_shade_each_tick() == 0, "before: a cart that does not read it needs no extra pictures");
    ok(load("@shader fn s(x: f32, y: f32) -> i64 { return 1; } @on_tick fn tick() { let c: i64 = before(1, 2); shade(s); }\n") < 0, "before: the game cannot call it");
    ok(diag().find("only a shader can read the picture of the tick before") != std::string::npos, "before: the message for the game says why (got: " + diag().substr(0, 160) + ")");
    // hostile carts: a stranger's cart that leans on before() cannot fill memory or time (plan 10.11): every cart keeps one 160 x 144 picture, whatever it does
    {
      // 8 calls in one picture that all read it, then 40 ticks: the work stays inside the console's limits and the log says so
      std::string many = "@shader fn s(x: f32, y: f32) -> i64 { return before(x as i64, y as i64) + 1; }\n@on_tick fn tick() {\n";
      for (int i = 0; i < 20; ++i) many += "  shade(s);\n";
      many += "}\n";
      ok(load(many) >= 0, "before hostile: 20 shade calls that read it load (the picture holds 8: " + diag().substr(0, 120) + ")");
      ec_log_clear();
      const auto t0 = std::chrono::steady_clock::now();
      for (int t = 0; t < 40; ++t) ec_tick(0);
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      ok(ms < 20000, "before hostile: 40 ticks of 20 calls that read it end in time (" + std::to_string(int(ms)) + " ms)");
      ok(ec_shade_count() <= 8, "before hostile: no more than 8 calls are kept (" + std::to_string(ec_shade_count()) + ")");
      {   // the author reads why in the cart's log (the page and the native program show it), once, with the shader's name and line
        const std::string lg(ec_log_ptr(), size_t(ec_log_len()));
        const size_t at = lg.find("more than 8 shade calls");
        ok(at != std::string::npos && lg.find("shader 's' (line 1)") != std::string::npos, "log: too many shade calls is in the cart's log with the name and the line (got: " + lg.substr(0, 200) + ")");
        ok(at != std::string::npos && lg.find("more than 8 shade calls", at + 1) == std::string::npos, "log: and said once, not in every tick");
      }
      // a read far outside the screen, with huge and negative numbers, gives 0 and does not touch memory
      ok(load("@shader fn s(x: f32, y: f32) -> i64 { return before(2000000000, 0 - 2000000000) + before(-1, -1) + before(160, 144) + before_light(1000000000, 3) + before_light(0 - 5, 70); }\n"
              "@on_tick fn tick() { cls(3); shade(s); }\n") >= 0, "before hostile: far reads load (" + diag().substr(0, 200) + ")");
      bool allzero = true;
      for (int t = 0; t < 5; ++t) { ec_tick(0); for (int i = 0; i < 160 * 144; ++i) allzero = allzero && ec_framebuffer()[i] == 0; }
      ok(allzero, "before hostile: reads outside the screen give 0");
      // reads in a loop: the step limit of a pixel refuses the cart that is too long, and one inside it ends in time
      ok(load("@shader fn s(x: f32, y: f32) -> i64 { let mut a: i64 = 0; for (let mut i: i64 = 0; i < 100000; i += 1) { a += before(i, i); } return a; }\n"
              "@on_tick fn tick() { shade(s); }\n") < 0 && diag().find("the limit is") != std::string::npos, "before hostile: a loop of 100,000 reads a pixel is refused by the step limit (" + diag().substr(0, 120) + ")");
      ok(load("@shader fn s(x: f32, y: f32) -> i64 { let mut a: i64 = 0; for (let mut i: i64 = 0; i < 100; i += 1) { a += before(i, i); } return a % 16; }\n"
              "@on_tick fn tick() { shade(s); }\n") >= 0, "before hostile: a loop of 100 reads loads");
      const std::clock_t t1 = std::clock();   // the processor time of this program: neighbours on the machine do not count
      for (int t = 0; t < 3; ++t) { ec_tick(0); (void)ec_framebuffer()[0]; }
      const double ms2 = double(std::clock() - t1) * 1000.0 / CLOCKS_PER_SEC;
      ok(ms2 < 15000, "before hostile: a loop of 100 reads a pixel, drawn after every tick, ends in time (" + std::to_string(int(ms2)) + " ms for 3 ticks)");
      // a load, a switch of cart and a reset all drop the picture: no cart sees another's
      ok(load("@shader fn s(x: f32, y: f32) -> i64 { return 9; }\n@on_tick fn tick() { shade(s); }\n") >= 0, "before hostile: the next cart loads");
      ec_tick(0);
      ok(load("@shader fn s(x: f32, y: f32) -> i64 { return before(x as i64, y as i64) + 1; }\n@on_tick fn tick() { shade(s); }\n") >= 0, "before hostile: a reader loads after another cart");
      ec_tick(0);
      ok(ec_framebuffer()[100] == 1, "before hostile: a cart does not see the picture of the cart before (first tick sees 0, so the colour is 1)");
    }
  }
  // ---- the GLSL's numbers have a point in every locale (the first cart of a windowed start loads while the window library may switch the locale) ----
  {
    const char* names[] = {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "fr_FR.utf8", "nl_NL.UTF-8", "es_ES.UTF-8", "it_IT.UTF-8", "pt_BR.UTF-8", "ru_RU.UTF-8", "de_DE", "fr_FR"};
    const char* got = nullptr;
    for (const char* n : names) {
      if (!std::setlocale(LC_NUMERIC, n)) continue;
      char probe[16];
      std::snprintf(probe, sizeof probe, "%.1f", 0.5);
      if (probe[1] != '.') { got = n; break; }
    }
    if (!got) {
      std::setlocale(LC_NUMERIC, "C");
      std::printf("shader_core_test: SKIP the comma locale check (no locale with a decimal comma is installed)\n");
    } else {
      const std::string src = "global t: f32 = 0.0;\n@shader\nfn p(x: f32, y: f32) -> i64 { return 11 + (sin(x * 0.25 + t) + y * 1.5) as i64; }\n@on_tick\nfn tick() { shade(p); }\n";
      const int rc = load(src);
      const std::string glsl = ec_shader_count() > 0 ? ec_shader_glsl(0) : "";
      std::setlocale(LC_NUMERIC, "C");
      ok(rc >= 0 && !glsl.empty(), std::string("comma locale (") + got + "): a shader cart loads");
      ok(glsl.find("0.25") != std::string::npos && glsl.find("1.5") != std::string::npos, "comma locale: the GLSL's numbers have a point");
      ok(glsl.find("0,25") == std::string::npos && glsl.find("1,5") == std::string::npos, "comma locale: no number with a comma in the GLSL");
    }
  }

  {   // J7 (plan 10.13): a NaN cast to a whole number is the lowest whole number on the processor as on the chips measured (Mesa, the handheld's Mali)
    std::string src;
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/nan_cast.ember").c_str(), "rb");
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(load(src) >= 0, "nan_cast: loads (" + diag().substr(0, 160) + ")");
    ec_shade_host(0);
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    ok(fb[20 * 160] == 5 && fb[70 * 160] == 7 && fb[120 * 160] == 5, "nan_cast: NaN and -inf are below 0 (colour 5), +inf above (colour 7): got " + std::to_string(fb[20 * 160]) + ", " + std::to_string(fb[70 * 160]) + ", " + std::to_string(fb[120 * 160]));
  }

  {   // what is no number, or an infinite one, becomes the same whole number in the noise on every machine: C++ leaves the cast open, and x86-64 made
      // the lowest whole number of a NaN and AArch64 a 0. A game may call noise, so it was not only a pixel. (Without the two rules of console_noise.hpp: red.)
    namespace nz = ember::console::nz;
    volatile float zero = 0.0f;
    const float nan = zero / zero, inf = 1.0f / zero;
    ok(nz::fl(nan) == -1073741824 && nz::fl(-inf) == -1073741824 && nz::fl(inf) == 1073741824 && nz::fl(-2.5f) == -3, "noise: the cell of a NaN, of both infinities and of -2.5");
    ok(nz::fx12(nan) == 0 && nz::fx12(inf) == 0 && nz::fx12(-inf) == 0 && nz::fx12(-0.25f) == 3072, "noise: the place in the cell of a NaN, of both infinities and of -0.25");
    ok(load("global z: f32 = 0.0;\n@shader fn s(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() {\n  cls(0);\n  let n: f32 = z / z;\n  pset(0, 0, 1 + (noise(n, 2.25) * 14.0) as i64);\n  pset(1, 0, 1 + (noise(1.0 / z, n, 2.25) * 14.0) as i64);\n  if (btnp(0)) { shade(s); }\n}\n") >= 0,
       "noise: the cart with a NaN loads");
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    ok(fb[0] == 1 + int(nz::noise2(-1073741824.0f, 2.25f) * 14.0f) && fb[1] == 1 + int(nz::noise3(1073741824.0f, -1073741824.0f, 2.25f) * 14.0f),
       "noise: in a game a NaN is the lowest place and an infinity the highest: got " + std::to_string(fb[0]) + ", " + std::to_string(fb[1]));
  }

  {   // J6 (plan 10.13): a plain array read outside the array is 0 on the processor too (it used to stop the pixel)
    std::string src;
    FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/array_far.ember").c_str(), "rb");
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    ok(load(src) >= 0, "array_far: loads (" + diag().substr(0, 160) + ")");
    ec_shade_host(0);
    ec_tick(0);
    const uint8_t* fb = ec_framebuffer();
    // pixel (0, 0): i = -8, cells[-8] = 0, cells[0] = 1, cells[-1] = 0: colour 1 + 1 % 7 = 2; pixel (40, 0): i = 2 -> cells[2] = 3, cells[0] = 1, cells[-41] = 0: 1 + 4 = 5
    ok(fb[0] == 2, "array_far: pixel 0,0 reads 0 outside the array (colour " + std::to_string(fb[0]) + ", wanted 2)");
    ok(fb[40] == 5, "array_far: pixel 40,0 reads inside the array (colour " + std::to_string(fb[40]) + ", wanted 5)");
    ok(!diag().empty() ? diag().find("stopped") == std::string::npos : true, "array_far: no pixel stopped");
  }

  {   // the pond example: after one drop and no rain, still water comes back to exactly flat (whole-number rounding must not leave stains)
    std::string src;
    FILE* f = std::fopen((std::string(kRepo) + "/console/examples/shaders/pond.ember").c_str(), "rb");
    if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    const std::string rain = "frame() % 120 == 2";
    const size_t at = src.find(rain);
    ok(at != std::string::npos, "pond: the rain line is where the test expects it");
    if (at != std::string::npos) src.replace(at, rain.size(), "frame() == 2");
    ok(load(src, 0) >= 0, "pond: loads (" + diag().substr(0, 160) + ")");   // (the JIT where there is one: 1,200 ticks of two 160 x 144 grids take minutes on the interpreter)
    ec_shade_host(0);
    int64_t peak = 0, last_nonzero = -1;
    for (int t = 0; t < 1200; ++t) {
      ec_tick(0);
      int64_t m = 0, mh = 0;
      for (int k = 0; k < 2; ++k) {
        const uint32_t* c = ec_shade_grid_cells(k);
        const int n = ec_shade_grid_info(k, 0) * ec_shade_grid_info(k, 1);
        for (int i = 0; i < n; ++i) m = std::max<int64_t>(m, std::llabs(int64_t(int32_t(c[i]))));
        if (k == 1) mh = m;
      }
      peak = std::max(peak, mh);
      if (m != 0) last_nonzero = t;
    }
    ok(peak > 5000, "pond: the drop makes a wave (peak height " + std::to_string(peak) + ")");
    ok(last_nonzero >= 0 && last_nonzero < 1100, "pond: after one drop every cell of both grids is exactly 0 again within 1100 ticks (last tick with a nonzero cell: " + std::to_string(last_nonzero) + ")");
  }

  {   // grids a shader fills (plan 10.12): the processor's copy against a model written here, cell by cell
    std::string src;
    {
      FILE* f = std::fopen((std::string(kRepo) + "/console/tests/shaders/grid_water.ember").c_str(), "rb");
      if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) src.append(b, n); std::fclose(f); }
    }
    const int grc = load(src); ok(grc >= 0, "grids: the water cart loads (" + std::to_string(grc) + " " + diag().substr(0, 300) + ")");
    ok(ec_shade_grid_count() == 2, "grids: two grids");
    ec_shade_host(0);
    constexpr int W = 40, H = 36;
    std::vector<int32_t> hh(W * H, 0), sp(W * H, 0);
    auto at = [&](const std::vector<int32_t>& v, int x, int y) -> int64_t { return (x < 0 || y < 0 || x >= W || y >= H) ? 0 : v[size_t(y) * W + x]; };
    bool same = true;
    int first = -1;
    for (int t = 0; t < 130; ++t) {
      ec_tick(0);
      const int fr = t + 1;   // frame() counts from 1 in the first tick
      const int64_t dx = 6 + (fr / 40 * 7) % 28, dy = 5 + (fr / 40 * 11) % 26;
      const bool drop = fr % 40 == 0;
      std::vector<int32_t> ns(W * H), nh(W * H);
      for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
          const int64_t h = at(hh, x, y), near = at(hh, x - 1, y) + at(hh, x + 1, y) + at(hh, x, y - 1) + at(hh, x, y + 1);
          ns[size_t(y) * W + x] = int32_t((at(sp, x, y) + (near - 4 * h) / 8) * 31 / 32);
        }
      sp = ns;
      for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
          const int64_t bump = (drop && (x - dx) * (x - dx) + (y - dy) * (y - dy) < 5) ? 1200 : 0;
          nh[size_t(y) * W + x] = int32_t(at(hh, x, y) + at(sp, x, y) + bump);
        }
      hh = nh;
      const uint32_t* gs = ec_shade_grid_cells(0);
      const uint32_t* gh = ec_shade_grid_cells(1);
      for (int i = 0; i < W * H && same; ++i)
        if (int32_t(gs[i]) != sp[size_t(i)] || int32_t(gh[i]) != hh[size_t(i)]) {
          same = false; first = t;
          std::printf("grid cell %d,%d tick %d: chip-side speed %d height %d, model speed %d height %d\n", i % W, i / W, t, int(int32_t(gs[i])), int(int32_t(gh[i])), int(sp[size_t(i)]), int(hh[size_t(i)]));
        }
    }
    ok(same, "grids: the processor's cells equal the model's for 130 ticks (first different tick " + std::to_string(first) + ")");
    int64_t energy = 0;
    for (int i = 0; i < W * H; ++i) energy += std::abs(hh[size_t(i)]);
    ok(energy > 1000, "grids: there is water moving (" + std::to_string(energy) + ")");
  }

  {   // hostile carts for grids (plan 10.12): the limits are stated and tested
    const auto gt0 = std::chrono::steady_clock::now();
    auto fails = [&](const std::string& body, const char* why, const char* word) {
      const int rc = load(body);
      ok(rc < 0 && diag().find(word) != std::string::npos, std::string("grids hostile: ") + why + " is refused (" + diag().substr(0, 140) + ")");
    };
    const std::string tick_fill = "@on_tick fn tick() { fill(g); shade(v); }\n@shader fn v(x: f32, y: f32) -> i64 { return g[x as i64, y as i64] & 15; }\n";
    fails("@grid(1025, 4) @shader fn g(x: i64, y: i64) -> i64 { return x; }\n" + tick_fill, "a side of 1,025", "from 1 to 1024");
    fails("@grid(0, 4) @shader fn g(x: i64, y: i64) -> i64 { return x; }\n" + tick_fill, "a side of 0", "from 1 to 1024");
    fails("@grid(1024, 1024) @shader fn g(x: i64, y: i64) -> i64 { return x; }\n@grid(8, 8) @shader fn h(x: i64, y: i64) -> i64 { return x; }\n" + tick_fill,
          "more than 4 MB of grids", "4 MB");
    {
      std::string five;
      for (int i = 0; i < 5; ++i) five += "@grid(8, 8) @shader fn g" + std::to_string(i) + "(x: i64, y: i64) -> i64 { return x; }\n";
      fails(five + "@on_tick fn tick() { fill(g0); }\n", "five grids", "4 grids");
    }
    fails("@grid(8, 8) @shader fn g(x: f32, y: f32) -> i64 { return 1; }\n" + tick_fill, "a grid shader with float arguments", "takes the cell");
    fails("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return before(x, y); }\n" + tick_fill, "a grid shader that reads the picture before", "works on cells");
    fails("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return pget(x, y); }\n" + tick_fill, "a grid shader that reads the picture", "works on cells");
    fails("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { fill(g); return 1; }\n" + tick_fill, "a shader that fills", "cannot fill");
    fails("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return x; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { shade(g); }\n", "shade of a grid's shader", "does not draw");
    fails("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return x; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { fill(v); shade(v); }\n", "fill of a picture shader", "takes the name of a grid");
    fails("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return x; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { let a: i64 = g[1, 2]; fill(g); shade(v); }\n",
          "the game reading a grid", "only a shader can read a grid");
    // far reads, negative and huge: 0, no memory touched
    ok(load("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return g[x - 1, y] + g[1000000000, 5] + g[0 - 5, 0 - 1000000000] + 1 + g[x, y]; }\n"
            "@shader fn v(x: f32, y: f32) -> i64 { return g[2000000000, 3] + g[0 - 7, 3] + 1; }\n@on_tick fn tick() { fill(g); shade(v); }\n") >= 0, "grids hostile: far reads load (" + diag().substr(0, 140) + ")");
    ec_shade_host(0);
    ec_tick(0);
    ec_tick(0);
    {
      const uint32_t* c = ec_shade_grid_cells(0);
      ok(c != nullptr && int32_t(c[0]) == 2 && int32_t(c[9]) == 3, "grids hostile: reads outside the grid are 0 (cells " + std::to_string(c ? int32_t(c[0]) : -1) + ", " + std::to_string(c ? int32_t(c[9]) : -1) + ")");
    }
    // twenty fills in one tick: the picture holds 8, the rest do nothing, and the time stays small
    {
      std::string many = "@grid(32, 32) @shader fn g(x: i64, y: i64) -> i64 { return g[x, y] + 1; }\n@shader fn v(x: f32, y: f32) -> i64 { return g[1, 1] & 15; }\n@on_tick fn tick() {\n";
      for (int i = 0; i < 20; ++i) many += "  fill(g);\n";
      many += "  shade(v);\n}\n";
      ok(load(many) >= 0, "grids hostile: twenty fills load");
      ec_shade_host(0);
      ec_tick(0);
      ec_tick(0);
      ok(ec_shade_fill_count() == 0 && int32_t(ec_shade_grid_cells(0)[0]) == 16, "grids hostile: of twenty fills a tick 8 count (cell after two ticks " + std::to_string(int32_t(ec_shade_grid_cells(0)[0])) + ")");
    }
    // a heavy shader over the biggest grid: on the chip it would take far longer than a picture may, so the fill is left out; the processor's version is bounded by its unit budget
    {
      ok(load("@grid(1024, 1024) @shader fn g(x: i64, y: i64) -> f32 { let mut a: f32 = 0.0; for (let mut i: i64 = 0; i < 150; i += 1) { a += sin(a + 1.0 + (x as f32)); } return a; }\n"
              "@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { fill(g); shade(v); }\n") >= 0, "grids hostile: the heaviest grid loads (" + diag().substr(0, 140) + ")");
      ec_shade_host(1);
      ec_log_clear();
      ec_tick(0);
      ok(ec_shade_fill_count() == 0, "grids hostile: a fill that may take far longer than a picture is left out (fills kept " + std::to_string(ec_shade_fill_count()) + ")");
      {
        const std::string lg(ec_log_ptr(), size_t(ec_log_len()));
        ok(lg.find("shader 'g' (line ") != std::string::npos && lg.find("`fill` is left out") != std::string::npos, "log: a fill left out is in the cart's log (got: " + lg.substr(0, 160) + ")");
      }
      ec_shade_host(0);
    }
    // a big grid on the processor: bounded in time, whatever the shader does
    {
      ok(load("@grid(512, 512) @shader fn g(x: i64, y: i64) -> i64 { return x + y + g[x, y]; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { fill(g); shade(v); }\n") >= 0, "grids hostile: a big grid loads");
      ec_shade_host(0);
      const auto t0 = std::chrono::steady_clock::now();
      for (int t = 0; t < 1; ++t) ec_tick(0);
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      ok(ms < 60000, "grids hostile: a tick over a grid of 262,144 cells ends in time (" + std::to_string(int(ms)) + " ms)");
    }
    // the processor's fills have a working limit: eight fills of a cheap function over the biggest grid (8.4 million cells a tick) charge a fixed amount a cell against the
    // picture's budget, so the "too heavy" latch fires in the first tick and the later ticks do no fills (without the charge every tick took about 2 seconds for ever)
    {
      ok(load("@grid(1024, 1024) @shader fn g(x: i64, y: i64) -> i64 { return x + y; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n"
              "@on_tick fn tick() { fill(g); fill(g); fill(g); fill(g); fill(g); fill(g); fill(g); fill(g); shade(v); }\n") >= 0, "grids hostile: eight fills of the biggest grid load");
      ec_shade_host(0);
      ec_tick(0);
      const auto t0 = std::chrono::steady_clock::now();
      for (int t = 0; t < 4; ++t) ec_tick(0);
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      ok(ms < 1500, "grids hostile: after the first tick the fills of eight big grids are given up, four more ticks take " + std::to_string(int(ms)) + " ms (limit 1500)");
    }
    // the charge leaves the real carts far below the limit: a 160 x 144 grid filled eight times a tick, every tick, for 120 ticks never gives up
    {
      ok(load("@grid(160, 144) @shader fn g(x: i64, y: i64) -> i64 { return g[x, y] + 1; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n"
              "@on_tick fn tick() { fill(g); fill(g); fill(g); fill(g); fill(g); fill(g); fill(g); fill(g); shade(v); }\n") >= 0, "grids hostile: eight fills of a 160 x 144 grid load");
      ec_shade_host(0);
      for (int t = 0; t < 120; ++t) ec_tick(0);
      ok(int32_t(ec_shade_grid_cells(0)[7]) == 960, "grids hostile: eight fills of a 160 x 144 grid a tick for 120 ticks all count (cell " + std::to_string(int32_t(ec_shade_grid_cells(0)[7])) + ")");
    }
    // a whole number that is -1 and one past 32 bits: the same cells on both sides (the chip's own cells are compared in shader_gl_test with grid_neg.ember)
    {
      ok(load("global big: i64 = 5000000000;\n@grid(4, 1) @shader fn g(x: i64, y: i64) -> i64 { return (x == 0) ? 0 - 1 : ((x == 1) ? big : ((x == 2) ? 0 - big : 0 - 3)); }\n"
              "@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { fill(g); shade(v); }\n") >= 0, "grids: negative cells and a global past 32 bits load");
      ec_shade_host(0);
      ec_tick(0);
      const uint32_t* c = ec_shade_grid_cells(0);
      ok(int32_t(c[0]) == -1 && int32_t(c[1]) == 2147483647 && int32_t(c[2]) == -2147483647 && int32_t(c[3]) == -3,
         "grids: cells -1, a global past 32 bits (nearest whole number, as the chip's uniform), its negative (the cut value negated), -3 (" + std::to_string(int32_t(c[0])) + " " + std::to_string(int32_t(c[1])) + " " +
             std::to_string(int32_t(c[2])) + " " + std::to_string(int32_t(c[3])) + ")");
    }
    // a load drops every grid: the next cart starts from zero
    ok(load("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return 7 + g[x, y]; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { fill(g); shade(v); }\n") >= 0, "grids hostile: a small grid loads");
    ec_shade_host(0);
    ec_tick(0);
    ok(int32_t(ec_shade_grid_cells(0)[5]) == 7, "grids hostile: first tick, cell 7");
    ok(load("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return g[x, y]; }\n@shader fn v(x: f32, y: f32) -> i64 { return 1; }\n@on_tick fn tick() { fill(g); shade(v); }\n") >= 0, "grids hostile: the next cart loads");
    ec_shade_host(0);
    ec_tick(0);
    ok(int32_t(ec_shade_grid_cells(0)[5]) == 0, "grids hostile: a cart does not see the grid of the cart before");
    // two `@grid` lines on one shader would make a grid that nothing fills (and a chip cannot make a grid of no cells): refused, with the name
    fails("@grid(4, 4) @grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return x; }\n" + tick_fill, "two @grid lines on one shader", "two `@grid` lines");
    // a negative number is a cell like any other (only a picture shader leaves a pixel with it)
    ok(load("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { if (x == 3) { return -1; } return 2; }\n" + tick_fill) >= 0, "grids: a grid's shader may return a negative number (" + diag().substr(0, 140) + ")");
    ec_shade_host(0);
    ec_tick(0);
    ok(int32_t(ec_shade_grid_cells(0)[3]) == -1 && int32_t(ec_shade_grid_cells(0)[4]) == 2, "grids: the negative number is the cell's value");
    // A host that hands the picture to the core for a while and takes it back with no tick in between (the pause screen of the handheld's program does that)
    // keeps what its chip holds: the grids and the picture before are forgotten only when a tick ends on the other side.
    {
      ec_shade_host(1);
      ok(load("@grid(8, 8) @shader fn g(x: i64, y: i64) -> i64 { return 7 + g[x, y]; }\n@shader fn v(x: f32, y: f32) -> i64 { return (g[1, 1] + before(x as i64, y as i64)) & 15; }\n@on_tick fn tick() { fill(g); shade(v); }\n") >= 0, "grids: the pause cart loads");
      ec_tick(0);
      ec_shade_fills_done();   // (the chip drew the fill)
      ec_tick(0);
      ec_shade_fills_done();
      const int e0 = ec_shade_epoch();
      ok(ec_shade_has_last() == 1, "grids: two ticks ran on the chip's side");
      ec_shade_host(0);        // the pause screen opens ...
      ec_shade_host(1);        // ... and closes: no tick ran in between
      ok(ec_shade_epoch() == e0 && ec_shade_has_last() == 1, "grids: a pause (the host flag off and on again with no tick between) forgets nothing (epoch " + std::to_string(e0) + " -> " + std::to_string(ec_shade_epoch()) + ")");
      ec_tick(0);
      ok(ec_shade_epoch() == e0 && ec_shade_fill_count() == 1, "grids: the tick after the pause goes on with the chip's grids");
      ec_shade_fills_done();
      ec_shade_host(0);        // the chip is gone for good: the next tick runs on the processor
      ok(ec_shade_epoch() == e0, "grids: nothing is forgotten before a tick runs on the other side");
      ec_tick(0);
      ok(ec_shade_epoch() != e0 && int32_t(ec_shade_grid_cells(0)[5]) == 7, "grids: a tick on the other side starts both from zero, and its own fill counts (cell " + std::to_string(int32_t(ec_shade_grid_cells(0)[5])) + ")");
      ec_tick(0);
      ok(int32_t(ec_shade_grid_cells(0)[5]) == 14, "grids: the processor goes on from there");
    }
    std::printf("grids hostile block: %d ms\n", int(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gt0).count()));
  }

  // ---- away(): what is drawn over everything (a HUD's rectangles, sprites, a cls) after a draw with a distance goes by whole rows. The three planes (colours, what waits on a
  //      shader, light) must be the ones the pixel way gives: the same draws made with pset, which takes the pixel way ----
  {
    std::string art;
    for (int j = 0; j < 6; ++j) { for (int i = 0; i < 9; ++i) art += (i + j) % 3 == 0 ? '.' : "0123456789abcdef"[7 + (i * 2 + j) % 5]; if (j < 5) art += "\\n"; }
    const std::string head =
        "global made: i64 = 0;\n"
        "@shader fn land(x: f32, y: f32) -> i64 { return 3 + (((x * 0.125) as i64 + (y * 0.125) as i64) & 3); }\n"
        "fn art(i: i64, j: i64) -> i64 { if ((i + j) % 3 == 0) { return 0 - 1; } return 7 + (i * 2 + j) % 5; }\n"
        "fn prect(x: i64, y: i64, w: i64, h: i64, c: i64) { for (let mut j: i64 = 0; j < h; j += 1) { for (let mut i: i64 = 0; i < w; i += 1) { pset(x + i, y + j, c); } } }\n"
        "fn pspr(x: i64, y: i64, f: i64) {\n"
        "    let k: i64 = (f & 4) != 0 ? 2 : 1;\n"
        "    for (let mut j: i64 = 0; j < 6; j += 1) { for (let mut i: i64 = 0; i < 9; i += 1) {\n"
        "        let c: i64 = art((f & 1) != 0 ? 8 - i : i, (f & 2) != 0 ? 5 - j : j);\n"
        "        if (c >= 0) { for (let mut a: i64 = 0; a < k; a += 1) { for (let mut b: i64 = 0; b < k; b += 1) { pset(x + i * k + a, y + j * k + b, c); } } }\n"
        "    } }\n"
        "}\n"
        "fn first() {\n"
        "    if (made == 0) { made = 1; sprite(\"" + art + "\", 3); }\n"
        "    cls(1); shade(land);\n"
        "    away(60); color(12); rect(10, 10, 50, 30);\n"
        "    away(20); spr(3, 30, 20, 0); spr(3, 90, 110, 4);\n"
        "    away(0 - 1);\n"
        "}\n"
        "fn last() { away(35); color(13); rect(30, 100, 80, 30); away(0 - 1); }\n";
    const char* draws[4] = {
        // whole rows
        "light(40); color(5); rect(0, 120, 160, 24); color(9); rect(40, 5, 30, 60); rect(0 - 5, 0 - 5, 20, 20); rect(150, 130, 40, 40);\n"
        "    light(70); spr(3, 44, 12, 0); spr(3, 100, 100, 1); spr(3, 0 - 3, 140, 2); spr(3, 156, 0 - 2, 3); spr(3, 70, 70, 4); spr(3, 0 - 5, 60, 5); spr(3, 150, 139, 6);",
        // the same, pixel by pixel
        "light(40); prect(0, 120, 160, 24, 5); prect(40, 5, 30, 60, 9); prect(0 - 5, 0 - 5, 20, 20, 9); prect(150, 130, 40, 40, 9);\n"
        "    light(70); pspr(44, 12, 0); pspr(100, 100, 1); pspr(0 - 3, 140, 2); pspr(156, 0 - 2, 3); pspr(70, 70, 4); pspr(0 - 5, 60, 5); pspr(150, 139, 6);",
        "light(30); cls(2); color(7); rect(3, 3, 5, 5);",
        "light(30); prect(0, 0, 160, 144, 2); prect(3, 3, 5, 5, 7);",
    };
    std::vector<uint8_t> planes[4];
    bool loaded = true;
    for (int v = 0; v < 4; ++v) {
      const std::string src = head + "@on_tick fn tick() {\n    first();\n    " + draws[v] + "\n    last();\n}\n";
      if (load(src) < 0) { loaded = false; std::fprintf(stderr, "away rows: load failed: %s\n", diag().c_str()); break; }
      ec_shade_host(1);        // the host draws the shader: the planes are read as the game left them
      ec_tick(0); ec_tick(0);
      planes[v].assign(ec_framebuffer(), ec_framebuffer() + 23040);
      planes[v].insert(planes[v].end(), ec_away_hu(), ec_away_hu() + 23040);
      planes[v].insert(planes[v].end(), ec_light_plane(), ec_light_plane() + 23040);
      ec_shade_host(0);
    }
    ok(loaded, "away rows: the four carts load");
    if (loaded) {
      auto differ = [&](int a, int b) { int n = 0; for (size_t i = 0; i < planes[a].size(); ++i) n += planes[a][i] != planes[b][i]; return n; };
      int waits = 0, over = 0;
      for (int i = 0; i < 23040; ++i) { waits += planes[0][23040 + i] >= 16; over += planes[0][i] == 5 || planes[0][i] == 9; }
      ok(waits > 300 && over > 3000, "away rows: the picture holds draws with a distance that wait on the shader and a HUD over them (" + std::to_string(waits) + ", " + std::to_string(over) + " pixels)");
      ok(differ(0, 1) == 0, "away rows: rectangles and sprites over everything leave the three planes as the pixel way does (" + std::to_string(differ(0, 1)) + " bytes differ)");
      ok(differ(2, 3) == 0, "away rows: a cls after a draw with a distance leaves the three planes as the pixel way does (" + std::to_string(differ(2, 3)) + " bytes differ)");
      ok(differ(0, 2) > 1000, "away rows: (the two pictures are not the same one)");
    }
  }

  {   // the vector rewrite leaves out the functions that have nothing of a vector (shader_prep.cpp, Census). Each way a vector can come into a function, one at a time and nothing else of
      // vectors beside it: were the function taken for one without, `+ - *` on a struct would reach the type check, and the cart would not load
    const std::string head = "struct Box { p: vec3; n: i64; }\nstruct Plain { a: i64; b: i64; }\nstruct Hit { id: i64; side: i64; u: f32; v: f32; far: f32; at: vec3; out: vec3; x: i64; y: i64; z: i64; }\nglobal gv: vec3;\nglobal ga: vec3[4];\nglobal gb: Box[2];\nglobal gr: f32 = 0.0;\n@grid(4, 4) global cells: u8[16];\n"
                             "fn give(k: i64) -> vec3 { return vec3(k as f32, 2.0, 3.0); }\nfn size(v: vec3) -> f32 { return length(v); }\nfn pl(k: i64) -> Plain { return Plain { a: k, b: k * 2 }; }\n"
                             "@shader fn s(x: f32, y: f32) -> i64 { return lit(3, 60); }\n";
    const std::pair<const char*, const char*> ways[] = {
        {"a global vector", "gv = gv + gv;"}, {"a function that gives one", "gr = size(give(1) * 2.0);"}, {"an array of them", "ga[0] = ga[1] - ga[2];"},
        {"a field of a struct", "gr = size(gb[1].p + gb[0].p);"}, {"the word vec3", "let a = vec3(1.0, 2.0, 2.0) * 3.0;"}, {"a `let` with its type", "let a: vec3 = gv; gr = size(a + a);"},
        {"a `let` without one", "let a = give(2); let b = a; gr = size(b - a);"}, {"length of a sum", "gr = length(give(1) + give(2));"}, {"dot", "gr = dot(give(1), give(2) * 2.0);"},
        {"the console's ray", "let a = vox_ray(3.0, 4.0) * 2.0;"}, {"the console's eye place", "let a = vox_pos() + vox_pos();"}, {"a vector in a loop's head", "for (let mut a: vec3 = gv; gr < 1.0; gr += 1.0) { gr = size(a + a) + 2.0; }"},
        {"`+=` on a vector", "gv += gv;"}, {"minus before one", "gv = -gv;"}, {"a struct handed on from a call's field", "gr = pl(3).b as f32;"}, {"a comma index", "cells[1, 2] = 3; gr = cells[1, 2] as f32;"}};
    for (const auto& w : ways) {
      const bool l = load(head + "fn only() { " + w.second + " }\n@on_tick fn tick() { only(); shade(s); }\n") >= 0;
      ok(l && ec_tick(0) == 0, std::string("a vector comes into a function by one way alone: ") + w.first + " (" + (l ? "" : diag().substr(0, 160)) + ")");
    }
  }
  {   // J6, last in the file (a stopped game makes the loads after it slow)
    // a helper that the game calls as well: in a pixel a read outside the array is 0, in the game it stops the game as in a cart without a shader
    const std::string helper = "global cells: u8[16];\nglobal far: i64 = 3;\nfn look(i: i64) -> i64 { return cells[i] as i64; }\n"
                               "@shader fn v(x: f32, y: f32) -> i64 { return 2 + look(99999) + look(0 - 4); }\n";
    ok(load(helper + "@on_tick fn tick() { let a: i64 = look(far); shade(v); }\n") >= 0, "shared helper: loads (" + diag().substr(0, 160) + ")");
    ec_shade_host(0);
    ok(ec_tick(0) == 0 && ec_framebuffer()[0] == 2, "shared helper: the game reads inside the array and goes on; the pixel reads 0 outside it (colour " + std::to_string(ec_framebuffer()[0]) + ")");
    ok(load(helper + "@on_tick fn tick() { far = 99999; let a: i64 = look(far); shade(v); }\n") >= 0, "shared helper (the game reads outside): loads");
    ec_shade_host(0);
    ok(ec_tick(0) == 1, "shared helper: a read outside the array in the game stops the game, as it does without a shader");
    ok(load(helper + "@on_tick fn tick() { far = 0 - 1; let a: i64 = look(far); shade(v); }\n") >= 0, "shared helper (the game reads before the array): loads");
    ec_shade_host(0);
    ok(ec_tick(0) == 1, "shared helper: a read before the array in the game stops the game");
  }

  // ---- two globals of one name, one of them in a namespace: the chip's text reads the cart's own, whichever stands first (it took the first) ----
  {
    const auto texts = [] { std::string t; for (int k = 0; k < ec_shader_count(); ++k) t += ec_shader_glsl(k); return t; };
    struct Twin { const char* what; const char* other; const char* own; const char* body; };
    const Twin twins[] = {
        {"a number", "global g_v: i64 = 9; fn use() -> i64 { return g_v; }", "global g_v: i64 = 2;", "return lit(1 + (x as i64 / 20 + g_v) % 14, 40);"},
        {"a number of another kind", "global g_v: f32 = 0.5; fn use() -> f32 { return g_v; }", "global g_v: i64 = 2;", "return lit(1 + (x as i64 / g_v) % 14, 40);"},
        {"a constant", "const g_v: i64 = 3; fn use() -> i64 { return g_v; }", "const g_v: i64 = 9;", "return lit(1 + (x as i64 / g_v) % 14, 40);"},
    };
    for (const Twin& t : twins) {
      const std::string other = std::string("namespace tw { ") + t.other + " }\n", own = std::string(t.own) + "\n", rest = std::string("@shader fn land(x: f32, y: f32) -> i64 { ") + t.body + " }\n@on_tick fn tick() { cls(1); shade(land); }\n";
      ok(load(own + rest) >= 0, std::string("two globals of one name, ") + t.what + ": loads alone (" + diag().substr(0, 160) + ")");
      const std::string alone = texts();
      ok(load(other + own + rest) >= 0, std::string("two globals of one name, ") + t.what + ": loads with the other before it (" + diag().substr(0, 160) + ")");
      const std::string before = texts();
      ok(load(own + other + rest) >= 0, std::string("two globals of one name, ") + t.what + ": loads with the other after it (" + diag().substr(0, 160) + ")");
      const std::string after = texts();
      ok(alone.size() > 500 && alone == before && alone == after, std::string("two globals of one name, ") + t.what + ": the chip's text is that of the cart without the other");
    }
    // a function of the namespace that a shader calls means the namespace's
    ok(load("global g_v: i64 = 2;\nnamespace tw { global g_v: i64 = 9; fn use() -> i64 { return g_v; } }\n@shader fn land(x: f32, y: f32) -> i64 { return lit(1 + (tw::use() + g_v) % 14, 40); }\n@on_tick fn tick() { cls(1); shade(land); }\n") >= 0, "two globals of one name, both read: loads (" + diag().substr(0, 160) + ")");
    const std::string both = texts();
    ok(both.find("uniform int e_g_v;") != std::string::npos && both.find("uniform int e_tw_ug_v;") != std::string::npos, "two globals of one name, both read: two uniforms, each its own");
  }

  std::printf("shader_core_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
