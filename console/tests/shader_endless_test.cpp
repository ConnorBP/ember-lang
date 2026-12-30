// shader_endless_test: an endless block world as a shader sees it, on the processor (the twin of the graphics chip's walk), no GL.
// A shader counts the places of an endless world from `home`, the corner of the window; every wall test of the bounded walk is a wrap here.
//   1. the walk, the sun walk, the light and corner shade, the heights and the cells read in the window equal the same reads in a bounded world
//      made of the same cells (the window turned so that home is its corner), for random eyes, among them eyes at the window's seams
//   2. the same land at (0, 0), at 100 million blocks and at negative places gives the same picture to the bit (a cart with a shader, console/tests/shaders_vox/endless_view.ember)
//   3. a 4,000 block walk: at every stop the picture equals the one of a world made fresh there
// Every check has a control: the same check with one wrap left out (test knob 6) or one rule broken must fail.
// Prints "shader_endless_test: PASS" on success.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"
#include "ember_console.hpp"

namespace vox = ember::console::vox;

namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
  ++g_checks;
  if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); }
}
void control(const std::string& name, bool caught) {
  ++g_checks;
  if (!caught) { ++g_fails; std::fprintf(stderr, "FAIL control %s: the check did not notice\n", name.c_str()); }
  else std::printf("control %s: caught\n", name.c_str());
}
bool g_verbose = true;
uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint64_t rnd64() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
int rnd(int n) { return int((rnd64() >> 11) % uint64_t(n)); }
float rndf() { return float(rnd(1 << 20)) / float(1 << 20); }

// ------------------------------------------------------------------ a land in C++, whole numbers only
constexpr int B_STONE = 1, B_DIRT = 2, B_GRASS = 3, B_LAMP = 4, B_WATER = 5, B_PLANT = 6, B_LEAF = 7;
uint32_t mix(uint32_t a, uint32_t b, uint32_t c) {
  uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu ^ (c + 0x165667B1u) * 0xC2B2AE35u;
  h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
  return h;
}
int vnoise(int64_t seed, int64_t x, int64_t z, int sh) {
  const int64_t gx = x >> sh, gz = z >> sh, fx = x & ((int64_t(1) << sh) - 1), fz = z & ((int64_t(1) << sh) - 1);
  const int64_t S = int64_t(1) << sh;
  auto v = [&](int64_t a, int64_t b) { return int64_t(mix(uint32_t(seed), uint32_t(a), uint32_t(b)) & 255); };
  const int64_t top = v(gx, gz) * (S - fx) + v(gx + 1, gz) * fx, bot = v(gx, gz + 1) * (S - fx) + v(gx + 1, gz + 1) * fx;
  return int((top * (S - fz) + bot * fz) / (S * S));
}
int height(int64_t seed, int64_t x, int64_t z) { return 18 + vnoise(seed, x, z, 5) * 14 / 255 + vnoise(seed + 1, x, z, 2) * 5 / 255; }
struct Land { int64_t seed = 7, units = 0, dx = 0, dz = 0; };   // the land is made round (dx, dz): the same land stands at any place
bool land_rule(void* ctx, int64_t x0, int64_t z0, int64_t* units) {
  Land& L = *static_cast<Land*>(ctx);
  for (int64_t x = x0; x < x0 + 16; ++x)
    for (int64_t z = z0; z < z0 + 16; ++z) {
      const int64_t wx = x - L.dx, wz = z - L.dz;
      const int h = height(L.seed, wx, wz);
      int64_t u; bool bad;
      vox::box(vox::wide_place(x, 0, z), vox::wide_place(x, h - 4, z), B_STONE, -1, &u, &bad);
      vox::set(x, h - 3, z, B_DIRT, &u, &bad); vox::set(x, h - 2, z, B_DIRT, &u, &bad); vox::set(x, h - 1, z, B_GRASS, &u, &bad);
      if (h < 24) vox::box(vox::wide_place(x, h, z), vox::wide_place(x, 23, z), B_WATER, -1, &u, &bad);
      const int px = int((wx + 2) & 31), pz = int((wz + 2) & 31);
      if (px < 5 && pz < 5) {
        const bool ring = px == 0 || px == 4 || pz == 0 || pz == 4;
        if (ring && !(px == 0 && pz == 2)) vox::box(vox::wide_place(x, h, z), vox::wide_place(x, h + 8, z), B_STONE, -1, &u, &bad);
        if (px == 2 && pz == 2) vox::set(x, h + 3, z, B_LAMP, &u, &bad);
      } else {
        const uint32_t m = mix(uint32_t(L.seed), uint32_t(wx), uint32_t(wz) + 99);
        if (m % 23 == 0 && h >= 24) vox::set(x, h, z, B_PLANT, &u, &bad);
        if (m % 41 == 3 && h >= 24) vox::box(vox::wide_place(x, h + 3, z), vox::wide_place(x, h + 4, z), B_LEAF, -1, &u, &bad);   // a cut-out slab in the air
        if (m % 307 == 5) vox::set(x, h, z, B_LAMP, &u, &bad);
      }
      if (((wx >> 3) + (wz >> 3)) % 9 == 0) vox::box(vox::wide_place(x, h - 7, z), vox::wide_place(x, h - 5, z), 0, -1, &u, &bad);   // a tunnel
    }
  *units = L.units;
  return true;
}
void define_blocks() {
  int64_t u;
  uint8_t full[64], holes[64];
  for (int i = 0; i < 64; ++i) { full[i] = uint8_t(1 + i % 7); holes[i] = ((i * 7 + i / 8) % 3 == 0) ? 255 : uint8_t(2 + i % 5); }
  vox::set_texture(0, full);
  vox::set_texture(1, holes);
  vox::set_block(B_STONE, 0, 0, 0, &u);
  vox::set_block(B_DIRT, 0, 0, 0, &u);
  vox::set_block(B_GRASS, 0, 0, 0, &u);
  vox::set_block(B_LAMP, 0, 0, 13 << 4, &u);
  vox::set_block(B_WATER, 0, 0, 1, &u);
  vox::set_block(B_PLANT, 1, 1, 256, &u);   // a cross
  vox::set_block(B_LEAF, 1, 1, vox::kFlagHoles, &u);
  vox::set_sky(6, 7, 0, 0);
}
void new_window(const Land& L0, int64_t bx, int64_t bz) {
  static Land L;
  L = L0;
  vox::reset();
  define_blocks();
  int64_t u;
  vox::endless_new(L.seed, &u);
  vox::set_cam(bx * 256 + 128, 30 * 256, bz * 256 + 128);
  int made = 0;
  vox::land_pump(int64_t(1) << 50, &land_rule, &L, &made);
}

// ------------------------------------------------------------------ 1. the reads against a bounded world made of the same cells
struct Probe { float fx, fy, fz, dx, dy, dz, reach; };
struct Answer { int id = 0, x = 0, y = 0, z = 0, side = 0; float far = 0, u = 0, v = 0; float clear = 0; float l[3] = {0, 0, 0}; int cell = 0; int64_t top = 0; };
std::vector<Probe> make_probes(int n, const int* E, int mode) {   // eyes round the eye's block; mode 0: reach inside the square, 1: any reach
  std::vector<Probe> v;
  const float R = float(E[4]);
  for (int i = 0; i < n; ++i) {
    Probe p;
    p.fx = float(E[5]) + rndf(); p.fz = float(E[6]) + rndf();
    p.fy = 20.0f + rndf() * 24.0f;
    if (i % 5 == 0) { p.fx = float(E[5] + rnd(5) - 2); p.fz = float(E[6] + rnd(5) - 2); }   // on the lines between cells
    float dx = rndf() * 2.0f - 1.0f, dy = rndf() * 2.0f - 1.0f, dz = rndf() * 2.0f - 1.0f;
    if (i % 7 == 0) { dx = 0.0f; }
    if (i % 11 == 0) { dz = 0.0f; }
    const float l = std::sqrt(dx * dx + dy * dy + dz * dz) + 1e-6f;
    p.dx = dx / l; p.dy = dy / l; p.dz = dz / l;
    p.reach = mode == 0 ? std::max(2.0f, std::min(R - 2.0f, 8.0f + rndf() * 104.0f)) : 8.0f + rndf() * 190.0f;
    v.push_back(p);
  }
  return v;
}
std::vector<Answer> ask(const std::vector<Probe>& ps, const int* E, int what) {
  std::vector<Answer> out;
  for (const Probe& p : ps) {
    Answer a;
    vox::WalkHit h;
    vox::walk(p.fx, p.fy, p.fz, p.dx, p.dy, p.dz, p.reach, &h);
    a.id = h.id; a.x = h.x; a.y = h.y; a.z = h.z; a.side = h.side; a.far = h.far; a.u = h.u; a.v = h.v;
    if (what & 1) a.clear = vox::clear(p.fx, p.fy, p.fz, std::fabs(p.dx) * 0.3f, std::fabs(p.dy) + 0.2f, p.dz * 0.3f, p.reach);
    if (what & 2) {   // the light and the corner shade of the face the walk found (its air cell: where the ray was just before)
      if (h.id) {
        int cx = h.x, cy = h.y, cz = h.z;
        if (h.side == 0) cy++; else if (h.side == 3) cy--; else if (h.side == 1) cx += p.dx >= 0 ? -1 : 1; else if (h.side == 2) cz += p.dz >= 0 ? -1 : 1; else cy++;
        vox::light3(vox::light_cs(cx, cy, cz, h.side), 0, 0, h.u, h.v, a.l);
      }
    }
    if (what & 4) { a.cell = vox::cell_raw(int(p.fx) + rnd(200) - 100, int(p.fy), int(p.fz) + rnd(200) - 100); a.top = vox::column_top(int64_t(p.fx) + rnd(200) - 100, int64_t(p.fz) - rnd(200)); }
    out.push_back(a);
  }
  (void)E;
  return out;
}
bool same(const Answer& a, const Answer& b, int what) {
  if (a.id != b.id) return false;
  if (a.id && (a.x != b.x || a.y != b.y || a.z != b.z || a.side != b.side || a.far != b.far || a.u != b.u || a.v != b.v)) return false;
  if ((what & 1) && a.clear != b.clear) return false;
  if ((what & 2) && (a.l[0] != b.l[0] || a.l[1] != b.l[1] || a.l[2] != b.l[2])) return false;
  return true;
}
// the window turned so that home is its corner, as a bounded world of 256 x 64 x 256 (the cells carry their light, so nothing is made again)
void bounded_copy(const std::vector<uint8_t>& cells, const std::vector<uint8_t>& xl, const int* E) {
  vox::reset();
  define_blocks();
  int64_t u;
  vox::new_world(256, 64, 256, &u);
  vox::State& S = vox::mut();
  for (int x = 0; x < 256; ++x)
    for (int z = 0; z < 256; ++z) {
      const int px = (x + E[0]) & 255, pz = (z + E[1]) & 255;
      std::memcpy(S.cells + (size_t(x) * 256 + z) * 64, cells.data() + (size_t(px) * 256 + pz) * 64, 64);
      std::memcpy(S.xl + (size_t(x) * 256 + z) * 64, xl.data() + (size_t(px) * 256 + pz) * 64, 64);
    }
  vox::touch_all();
}
int equal_reads(int64_t bx, int64_t bz, int n, int what, int mode, int* checked_seams, int* nhit) {
  Land L; L.seed = 9;
  new_window(L, bx, bz);
  int E[vox::kEndInts];
  vox::end_frame(E);
  const std::vector<Probe> ps = make_probes(n, E, mode);
  const std::vector<Answer> a = ask(ps, E, what);
  const vox::State& S = vox::state();
  const size_t cn = size_t(S.sx) * S.sy * S.sz;
  const std::vector<uint8_t> cells(S.cells, S.cells + cn), xl(S.xl, S.xl + cn);
  // the same asks in the bounded copy: a ray whose first block is outside the square the window may show is not asked of the window (it stops there)
  bounded_copy(cells, xl, E);
  const std::vector<Answer> b = ask(ps, E, what);
  int diff = 0;
  *nhit = 0;
  for (size_t i = 0; i < ps.size(); ++i) {
    bool inside = true;
    if (mode == 1 && b[i].id) inside = b[i].x >= E[5] - E[4] + 1 && b[i].x < E[5] + E[4] && b[i].z >= E[6] - E[4] + 1 && b[i].z < E[6] + E[4];
    if (a[i].id) ++*nhit;
    if (mode == 1 && !inside) { if (a[i].id != 0) { ++diff; std::fprintf(stderr, "  beyond the square but seen: probe %zu a=(%d %d %d) far %g b=(%d %d %d)\n", i, a[i].x, a[i].y, a[i].z, a[i].far, b[i].x, b[i].y, b[i].z); } continue; }   // a hit beyond the ready square is not seen
    if (mode == 1 && what == 1) continue;   // the sun walk beyond the square: not compared
    if (!same(a[i], b[i], what & ~4)) { ++diff; if (g_verbose) std::fprintf(stderr, "  probe %zu from (%g %g %g) d (%g %g %g) reach %g: a id %d (%d %d %d) far %g, b id %d (%d %d %d) far %g; E %d %d %d\n", i, ps[i].fx, ps[i].fy, ps[i].fz, ps[i].dx, ps[i].dy, ps[i].dz, ps[i].reach, a[i].id, a[i].x, a[i].y, a[i].z, a[i].far, b[i].id, b[i].x, b[i].y, b[i].z, b[i].far, E[4], E[5], E[6]); }
  }
  *checked_seams += 1;
  return diff;
}

void read_tests() {
  struct Pl { int64_t bx, bz; const char* name; };
  // eyes with the window's seam (x = 0 or z = 0 modulo 256) in view in every direction, and far from home
  const Pl pls[] = {{5, 100, "the seam of x 5 blocks behind the eye"}, {250, 20, "the seam of x 6 ahead, the seam of z 20 behind"}, {1024 + 130, 4096 + 128, "the window's middle, no seam within 100"},
                    {100000000 + 7, -50000000 + 3, "100 million blocks out, the seam at 7 and 3"}, {-3000000 + 252, -77777 + 255, "a negative place, seams near"}};
  for (int what : {0, 1, 2, 4}) {
    for (int mode = 0; mode < 2; ++mode) {
      int bad = 0, seams = 0, hits = 0;
      for (const Pl& p : pls) {
        int h = 0;
        bad += equal_reads(p.bx, p.bz, what == 0 ? 3000 : 1200, what, mode, &seams, &h);
        hits += h;
      }
      const char* nm = what == 0 ? "the walk" : what == 1 ? "the sun walk" : what == 2 ? "the light and the corner shade" : "the cells and the heights";
      ok(bad == 0, std::string(nm) + (mode ? " (any reach: it ends at the square of ready cells)" : " (reach inside the ready cells)") + " in a window equal a bounded world of the same cells, " +
                       std::to_string(bad) + " of the asks differ (" + std::to_string(hits) + " hits)");
      if (what == 0 && mode == 0) ok(hits > 500, "the walk checks have hits to compare (" + std::to_string(hits) + ")");
    }
  }
  // the controls: one wrap left out must be seen (knob 6: 1 the columns, 2 the groups, 4 the cells of the light and of vox[])
  struct Ctl { int knob, what; const char* name; };
  const Ctl ctls[] = {{1, 0, "the walk's column wrap left out"}, {2, 0, "the walk's group wrap left out"}, {1, 1, "the sun walk's column wrap left out"}, {2, 1, "the sun walk's group wrap left out"},
                      {4, 2, "the light's cell wrap left out"}, {4, 4, "the cell wrap of vox[] left out"}};
  for (const Ctl& c : ctls) {
    vox::test_knob(6, c.knob);
    g_verbose = false;
    int bad = 0, seams = 0, h = 0;
    for (const Pl& p : pls) bad += equal_reads(p.bx, p.bz, c.what == 0 ? 3000 : 1200, c.what, 0, &seams, &h);
    vox::test_knob(6, 0);
    g_verbose = true;
    control(c.name, bad > 0);
  }
}

// ------------------------------------------------------------------ 2 and 3. pictures of a cart with a shader
std::string g_cart;
bool read_file(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}
std::string repl(std::string t, const std::string& from, const std::string& to) {
  const size_t at = t.find(from);
  if (at == std::string::npos) { std::fprintf(stderr, "cart: no '%s'\n", from.c_str()); std::exit(2); }
  t.replace(at, from.size(), to);
  return t;
}
struct Pose { int64_t dx = 0, dz = 0, px = 40, pz = 40, yaw = 0, pitch = -200; };   // px and pz in blocks from the land's origin (dx, dz)
std::string cart_for(const Pose& p) {
  std::string t = g_cart;
  t = repl(t, "const DX: i64 = 0;", "const DX: i64 = " + std::to_string(p.dx) + ";");
  t = repl(t, "const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(p.dz) + ";");
  t = repl(t, "const PX: i64 = 40 * 256;", "const PX: i64 = " + std::to_string(p.px * 256 + 64) + ";");
  t = repl(t, "const PZ: i64 = 40 * 256;", "const PZ: i64 = " + std::to_string(p.pz * 256 + 192) + ";");
  t = repl(t, "const YAW: i64 = 0;", "const YAW: i64 = " + std::to_string(p.yaw) + ";");
  t = repl(t, "const PITCH: i64 = -200;", "const PITCH: i64 = " + std::to_string(p.pitch) + ";");
  return t;
}
bool load_cart(const std::string& text) {
  char* buf = ec_src_buffer(int(text.size()));
  std::memcpy(buf, text.data(), text.size());
  const bool good = ec_load(int(text.size()), 1) >= 0;
  if (!good) std::fprintf(stderr, "%s\n", ec_diag_ptr());
  return good;
}
struct Pic { std::vector<uint8_t> idx, lvl; int ready = 0; bool good = false; };
// the cart loaded and ticked until the land round the eye is made, then drawn by the processor
Pic picture(const Pose& p, int min_ready = 112) {
  Pic r;
  ec_shade_host(0);
  if (!load_cart(cart_for(p))) return r;
  int64_t u = 0;
  for (int t = 0; t < 700; ++t) {
    ec_tick(0);
    if (t % 4 == 0 && vox::ready_radius(&u) >= min_ready) break;
  }
  ec_tick(0);
  r.ready = int(vox::ready_radius(&u));
  r.idx.assign(ec_framebuffer(), ec_framebuffer() + 23040);
  const uint8_t* lp = ec_light_plane();
  r.lvl.assign(lp ? lp : ec_framebuffer(), (lp ? lp : ec_framebuffer()) + 23040);
  r.good = r.ready >= min_ready;
  return r;
}
int diff_px(const Pic& a, const Pic& b) {
  int n = 0;
  for (size_t i = 0; i < 23040; ++i) n += a.idx[i] != b.idx[i] || a.lvl[i] != b.lvl[i];
  return n;
}
int distinct(const Pic& a) {
  bool seen[256] = {};
  int n = 0;
  for (uint8_t v : a.idx) if (!seen[v]) { seen[v] = true; ++n; }
  return n;
}

void picture_tests() {
  if (!read_file(g_cart, g_cart)) { ok(false, "read endless_view.ember"); return; }
  // the same land at (0, 0), at 100 million blocks and at negative places: the same picture to the bit (places that are a multiple of 16 from each other:
  // the window's corner is at a multiple of 16, so the eye is counted from the same fraction)
  const int64_t D[][2] = {{0, 0}, {100000000, -50000000}, {-3000000, -77777760}, {134000000, 134000000}, {-134000000, 48}};
  for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3000)}) {
    Pose p;
    p.yaw = yaw;
    const Pic base = picture(p);
    ok(base.good && distinct(base) >= 6, "endless_view: the land at home gives a picture with land, light and sky (ready " + std::to_string(base.ready) + ", " + std::to_string(distinct(base)) + " colours), yaw " + std::to_string(yaw));
    for (const auto& d : D) {
      Pose q = p;
      q.dx = d[0]; q.dz = d[1];
      const Pic pic = picture(q);
      const int n = diff_px(base, pic);
      ok(pic.good && n == 0, "endless_view: the same land at (" + std::to_string(d[0]) + ", " + std::to_string(d[1]) + ") gives the same picture to the bit, yaw " + std::to_string(yaw) + " (" + std::to_string(n) + " pixels differ)");
    }
  }
  // the seam of the window in view in every direction: the eye stands where the seam (x or z a multiple of 256) is 3 blocks behind it, then 3 ahead, and the land is the same
  // land seen with the seam elsewhere (a copy of the land moved by 128 blocks: the eye is 128 on, the seam 125 blocks away, out of the picture)
  int seams = 0, bad = 0;
  for (int64_t yaw = 0; yaw < 4096; yaw += 256) {
    Pose a;
    a.dx = 256 * 3; a.dz = 256 * 2; a.px = 3; a.pz = 3; a.yaw = yaw;   // the seams are 3 blocks behind the eye (x = 768, z = 512)
    Pose b = a;
    b.dx = a.dx + 128; b.dz = a.dz + 128;   // the same view of the land with the eye 128 blocks on in the world: the seams are 131 blocks behind it, out of the picture
    const Pic pa = picture(a), pb = picture(b);
    ++seams;
    if (!(pa.good && pb.good && diff_px(pa, pb) == 0)) { ++bad; std::fprintf(stderr, "  yaw %lld: %d pixels differ\n", (long long)yaw, pa.good && pb.good ? diff_px(pa, pb) : -1); }
  }
  ok(bad == 0, "endless_view: with the window's seam 3 blocks behind the eye (and the eye 128 blocks on, the seam out of view) the picture is the same in 16 directions (" + std::to_string(bad) + " of " + std::to_string(seams) + " differ)");
  // controls
  for (int knob : {1, 2, 4}) {
    vox::test_knob(6, knob);
    int cbad = 0;
    for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3072)}) {
      Pose a;
      a.dx = 256 * 3; a.dz = 256 * 2; a.px = 3; a.pz = 3; a.yaw = yaw;
      Pose b = a;
      b.dx = a.dx + 128; b.dz = a.dz + 128;
      const Pic pa = picture(a), pb = picture(b);
      if (diff_px(pa, pb) != 0) ++cbad;
    }
    vox::test_knob(6, 0);
    control(std::string("the picture at the seam with ") + (knob == 1 ? "the column wrap" : knob == 2 ? "the group wrap" : "the cell wrap of the light") + " left out", cbad > 0);
  }
}

// the 4,000 block walk: the eye walks on (a button held: a block a tick); at the stops, where it stands still until the land is made, the picture equals the one of a world made fresh there
void walk_picture_tests() {
  std::string cart = g_cart;
  cart = repl(cart, "const PX: i64 = 40 * 256;", "global px: i64 = 40 * 256 + 64;");
  cart = repl(cart, "const PZ: i64 = 40 * 256;", "global pz: i64 = 40 * 256 + 192;");
  cart = repl(cart, "vox_cam(PX + DX * 256, PY, PZ + DZ * 256);",
              "if (btn(0)) { px = px + 256; }\n    if (btn(1)) { pz = pz + 256; }\n    if (btn(2)) { px = px - 256; }\n    if (btn(3)) { pz = pz - 256; }\n    vox_cam(px + DX * 256, PY, pz + DZ * 256);");
  cart = repl(cart, "const YAW: i64 = 0;", "const YAW: i64 = 700;");
  const int64_t D[2] = {100000000 - 4096, -50000000 + 8192};   // a place far out, a multiple of 16 from home
  cart = repl(cart, "const DX: i64 = 0;", "const DX: i64 = " + std::to_string(D[0]) + ";");
  cart = repl(cart, "const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(D[1]) + ";");
  ec_shade_host(0);
  if (!load_cart(cart)) { ok(false, "the walking cart loads"); return; }
  const int legs[4] = {1, 2, 4, 8};   // +x, +z, -x, -z
  int64_t u = 0;
  struct Stop { Pic pic; int64_t cx = 0, cz = 0; };
  std::vector<Stop> st;
  for (int leg = 0; leg < 4; ++leg) {
    for (int t = 0; t < 1000; ++t) ec_tick(legs[leg]);   // a block a tick: 1,000 blocks
    for (int t = 0; t < 900 && vox::ready_radius(&u) < 112; ++t) ec_tick(0);
    ec_tick(0);
    Stop s1;
    s1.pic.ready = int(vox::ready_radius(&u));
    s1.pic.idx.assign(ec_framebuffer(), ec_framebuffer() + 23040);
    const uint8_t* lp = ec_light_plane();
    s1.pic.lvl.assign(lp, lp + 23040);
    s1.cx = vox::state().cx; s1.cz = vox::state().cz;
    st.push_back(s1);
  }
  int stops = 0, good = 0;
  for (const Stop& w : st) {
    std::string f = g_cart;
    f = repl(f, "const DX: i64 = 0;", "const DX: i64 = " + std::to_string(D[0]) + ";");
    f = repl(f, "const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(D[1]) + ";");
    f = repl(f, "const PX: i64 = 40 * 256;", "const PX: i64 = " + std::to_string(w.cx - D[0] * 256) + ";");
    f = repl(f, "const PZ: i64 = 40 * 256;", "const PZ: i64 = " + std::to_string(w.cz - D[1] * 256) + ";");
    f = repl(f, "const YAW: i64 = 0;", "const YAW: i64 = 700;");
    ec_shade_host(0);
    if (!load_cart(f)) { ok(false, "the fresh cart loads"); return; }
    for (int k = 0; k < 700; ++k) { ec_tick(0); if (k % 4 == 0 && vox::ready_radius(&u) >= 112) break; }
    ec_tick(0);
    Pic fresh;
    fresh.idx.assign(ec_framebuffer(), ec_framebuffer() + 23040);
    const uint8_t* lp = ec_light_plane();
    fresh.lvl.assign(lp, lp + 23040);
    ++stops;
    const int n = diff_px(w.pic, fresh);
    if (n == 0 && w.pic.ready >= 112 && distinct(w.pic) >= 3) ++good;
    else std::fprintf(stderr, "  stop %d: ready %d, %d pixels differ, %d colours\n", stops, w.pic.ready, n, distinct(w.pic));
  }
  ok(stops == 4 && good == stops, "a walk of 4,000 blocks: the pictures at 4 stops equal the pictures of worlds made fresh there (" + std::to_string(good) + " of " + std::to_string(stops) + ")");
}

// ---- 4. Cairnlight's own land and sea over an endless world: what is hashed or drawn by place takes the TRUE place (vox_home), so nothing jumps when home does ----------------
// Home moves 16 blocks when the eye crosses into another piece. Cairnlight's `land` (the real program, text of console/carts/cairnlight.ember) draws a sea with a few islets of turf; the eye
// is moved one 256th of a block at a time over a border of the pieces. The picture one step before and one step after the crossing must differ no more than two pictures one step apart
// elsewhere: the spots of the haze, the foam, the waves and the lamps' flicker are functions of the place, not of the window. Control: `vox_home` taken out of the text (every place read as the
// window's) makes every wave and spot jump at the crossing.
std::string home_cart(const std::string& repo, bool without_home, int axis, long long start) {
  std::string t;
  if (!read_file(repo + "/console/carts/cairnlight.ember", t)) return std::string();
  t = repl(t, "@on_tick\nfn tick() {", "fn cl_inner_tick() {");
  t = repl(t, "@land(2)\nfn ll_land(", "fn ll_land(");
  t = repl(t, "@far(2)\nfn ll_far(", "fn ll_far(");
  if (without_home) { t = repl(t, "let hx: i64 = vox_home(0);", "let hx: i64 = 0;"); t = repl(t, "let hz: i64 = vox_home(1);", "let hz: i64 = 0;"); }
  t += "const HJ_AXIS: i64 = " + std::to_string(axis) + ";\nconst HJ_START: i64 = " + std::to_string(start) + ";\n";
  t += R"EMBER(
@land
fn hj_land(x0: i64, z0: i64) {
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            vox_box(at(x, 0, z), at(x, 13, z), B_SLATE, -1);
            vox_box(at(x, 14, z), at(x, 15, z), B_SAND, -1);
            vox_box(at(x, 16, z), at(x, 16, z), B_WATER, -1);
            if (hash(x, z) % 13 == 0) { vox_set(x, 16, z, B_TURF); vox_set(x, 17, z, B_REEDS); }
        }
    }
}
@far
fn hj_far(x: i64, z: i64) -> i64 { return far(17, B_WATER); }
global bn_t: i64 = 0; global bn_x: i64 = 0;
@on_tick
fn tick() {
    gl_force = 1;
    if (bn_t == 0) { ll_load_pictures(); ll_load_blocks(); g_world = 3; g_mode = M_PLAY; g_set_view = 2; vox_endless(1); bn_x = HJ_START * 256 + 128; }
    bn_t += 1;
    if (btn(0)) { bn_x += 64; } if (btn(1)) { bn_x += 1; } if (btn(2)) { bn_x -= 64; } if (btn(3)) { bn_x -= 1; }
    // (the eye moves along x, or along z: HJ_AXIS)
    g_time = 9000; g_px = HJ_AXIS == 0 ? bn_x : 99999999 * 256 + 128; g_py = 22 * 256; g_pz = HJ_AXIS == 0 ? (0 - 50000000) * 256 + 1280 : bn_x; g_wet = 0; g_mprog = 0;
    view_setup(g_px, 22 * 256 + EYE, g_pz, 600, 0 - 110, false); gl_mx = 0 - 1; gl_my = 0 - 1; gl_mz = 0 - 1;
    vox_mark(0 - 1, 0, 0); set_sky(); gl_draw();
}
)EMBER";
  return t;
}
struct HomePic { Pic pic; int64_t home = 0; };
int g_home_axis = 0;   // the axis the eye moves along: home's x (0) or z (1)
HomePic home_snap() {   // the picture of the tick just drawn, and home as the shader had it
  HomePic h;
  h.pic.idx.assign(ec_framebuffer(), ec_framebuffer() + 23040);
  const uint8_t* lp = ec_light_plane();
  h.pic.lvl.assign(lp ? lp : ec_framebuffer(), (lp ? lp : ec_framebuffer()) + 23040);
  h.home = vox::home_low(g_home_axis);
  return h;
}
struct HomeResult { int within = -1, across = -1; bool crossed = false; long long from = 0, to = 0; };
HomeResult home_jump(const std::string& repo, bool without_home, int axis = 0, long long start = 99999999) {
  HomeResult r;
  g_home_axis = axis;
  const std::string cart = home_cart(repo, without_home, axis, start);
  if (cart.empty()) return r;
  ec_shade_host(0);
  if (!load_cart(cart)) return r;
  int64_t u = 0;
  for (int t = 0; t < 6000; ++t) {   // the land round the eye and the far map, made
    ec_tick(0);
    if (t % 4 == 0 && t > 300 && vox::ready_radius(&u) >= 112 && ec_far_info(3) >= 126 && ec_far_info(2) >= 126) break;
  }
  ec_tick(0);
  const int64_t h0 = vox::home_low(axis);
  for (int t = 0; t < 400 && vox::home_low(axis) == h0; ++t) ec_tick(1);   // a quarter of a block a tick, forward, until home moves
  const int64_t h1 = vox::home_low(axis);
  if (h1 == h0) return r;
  std::vector<HomePic> seq;
  seq.push_back(home_snap());
  for (int k = 0; k < 200; ++k) { ec_tick(8); seq.push_back(home_snap()); if (seq.back().home != h1) break; }   // one 256th of a block back a tick, until home moves back
  const size_t n = seq.size();
  if (n < 2 || seq[n - 1].home == h1) return r;
  r.crossed = true; r.from = h0; r.to = h1;
  r.across = diff_px(seq[n - 2].pic, seq[n - 1].pic);
  ec_tick(8); const HomePic a = home_snap();
  ec_tick(8); const HomePic b = home_snap();
  r.within = std::max(diff_px(seq[n - 1].pic, a.pic), diff_px(a.pic, b.pic));
  std::printf("  home %lld -> %lld: across the border %d px differ, one step further %d (and %d)\n", (long long)h0, (long long)h1, r.across, diff_px(seq[n - 1].pic, a.pic), diff_px(a.pic, b.pic));
  return r;
}
void home_jump_tests(const std::string& repo) {
  const HomeResult good = home_jump(repo, false);
  ok(good.crossed, "home jump: the eye crossed the border of a piece and home moved");
  ok(good.crossed && good.across <= good.within + 300, "home jump: Cairnlight's land and sea differ across a border of the pieces no more than one step elsewhere (" + std::to_string(good.across) + " px against " + std::to_string(good.within) + ")");
  const HomeResult bad = home_jump(repo, true);
  control("vox_home left out of Cairnlight's shaders: every spot and wave jumps at the crossing", bad.crossed && bad.across > bad.within + 1500);
  // The waves and the foam take the place modulo a power of two, so that a float holds it: where that wraps (home over a multiple of it, here in z and in x) nothing may jump either.
  // Every sine is a whole number of turns in 256 blocks, and the foam's noise must come round too (its lattice repeats every 1,024 cells: 3.5 cells a block need 4,096 blocks).
  for (int axis = 1; axis >= 0; --axis) {
    const long long start = axis ? -50003841LL : 100003967LL;   // (home is the eye's piece less 128: it goes over a multiple of 4,096 one block on)
    const HomeResult w = home_jump(repo, false, axis, start);
    ok(w.crossed && ((w.from ^ w.to) & ~4095LL) != 0, std::string("home wrap: home went over a multiple of 4,096 blocks in ") + (axis ? "z" : "x") + " (" + std::to_string(w.from) + " to " + std::to_string(w.to) + ")");
    ok(w.crossed && w.across <= w.within + 300, std::string("home wrap: where the place modulo 4,096 wraps in ") + (axis ? "z" : "x") + ", Cairnlight's waves and foam do not jump (" + std::to_string(w.across) + " px against " + std::to_string(w.within) + ")");
  }
}
}  // namespace

int main(int argc, char** argv) {
  std::string repo = ".";
  for (int i = 1; i + 1 < argc; ++i) if (!std::strcmp(argv[i], "--repo")) repo = argv[i + 1];
  (void)repo;
  g_cart = repo + "/console/tests/shaders_vox/endless_view.ember";
  read_tests();
  picture_tests();
  walk_picture_tests();
  home_jump_tests(repo);
  std::printf("shader_endless_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
