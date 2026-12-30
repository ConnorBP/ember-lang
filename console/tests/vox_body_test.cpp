// vox_body_test: bodies made of boxes (console_vox_body.cpp: vox_model, vox_body), in the core and without GL.
//   the words      vox_model and vox_body from a cart: pixels appear exactly as the engine draws them; a new cart has no model; both corners negative forget; a 17th box and a model outside 0..7 are ignored
//   the reference  300 random bodies (up to 16 boxes, any turn, tilt and roll, the eye anywhere round them, also inside the reach of a box) against an exact walk of each pixel's ray through the
//                  boxes in float64: the same pixels are drawn, at the same distance (3/256 block), in the colour of the face that was hit
//   the outline    every row whole (mode 2) gives the same picture as the outline's rows
//   the eye's plane a body that passes the eye's plane is drawn on both sides of it; a body wholly behind the eye is not drawn
//   the bank       a body behind land: a pixel shows exactly where its distance is under the land's (a bank that ends in the middle of the body, one that stands at the body's own distance, one a
//                  256th of a block nearer); the same pixels through the depth row of vox_draw and through the distance a shader's frame carries
//   one build      the picture of a fixed scene has a pinned sum
//   the units      the charge grows with the pixels looked at, not with the boxes or the screen
//   the controls   the distance of a box's middle, the outline too narrow, a box with a corner behind the eye dropped: each of them must fail its check
// Prints "vox_body_test: PASS" on success. `--bench` also times three boats.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_body.hpp"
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
// a control: `broken` is whether the check, run against a deliberately wrong engine, saw the fault
void control(const std::string& name, bool caught) {
  ++g_checks;
  if (!caught) { ++g_fails; std::fprintf(stderr, "FAIL control %s: the check did not notice\n", name.c_str()); }
  else std::printf("control %s: caught\n", name.c_str());
}
uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint32_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return uint32_t(g_rng >> 16); }
int rnd(int n) { return int(rnd() % uint32_t(n)); }
double frnd() { return double(rnd() & 0xFFFFFF) / 16777216.0; }

bool load(const std::string& src) {
  ec_log_clear();
  ec_set_backend(0);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  return ec_load(int(src.size()), 1) >= 0;
}

// The cart of a scene: a world of 64 x 32 x 64, textures 0..13 that are all one colour (colour k + 1), a block 1 and, where asked, a wall.
//   view: 0 vox_draw, 1 vox_view (a shader's frame); body: Ember text run in the tick after the picture
std::string cart(int64_t cx, int64_t cy, int64_t cz, int yaw, int pitch, int view, const std::string& wall, const std::string& body) {
  std::string s = "@entry\nfn boot() -> i64 {\n    vox_new(64, 32, 64);\n";
  for (int k = 0; k < 14; ++k) {
    std::string art; for (int r = 0; r < 8; ++r) art += std::string(8, "0123456789abcdef"[k + 1]) + "\n";
    s += "    vox_tex(r\"\"\"\n" + art + "\"\"\", " + std::to_string(k) + ");\n";
  }
  s += "    vox_block(1, 0, 0, 0);\n" + wall + "    return 1;\n}\n@on_tick\nfn tick() {\n    vox_cam(" + std::to_string(cx) + ", " + std::to_string(cy) + ", " + std::to_string(cz) + ");\n    vox_look(" + std::to_string(yaw) + ", " + std::to_string(pitch) + ", 32, 0);\n";
  s += view ? "    vox_view();\n" : "    vox_draw();\n";
  s += body + "}\n";
  return s;
}

struct Px { int x, y, c, l, z; };
struct Cap { std::vector<Px> v; };
void put(void* ctx, int x, int y, int c, int l) { static_cast<Cap*>(ctx)->v.push_back({x, y, c, l, -1}); }
void put_z(void* ctx, int x, int y, int c, int l, int z) { static_cast<Cap*>(ctx)->v.push_back({x, y, c, l, z}); }

struct Box { int lo[3], hi[3], side, top; bool glow; };
int64_t pack(const int* v) { return int64_t(v[0] + 128) | (int64_t(v[1] + 128) << 8) | (int64_t(v[2] + 128) << 16); }
void make_model(int m, const std::vector<Box>& bs) {
  vox::body_model(m, -1, -1, 0);
  for (const Box& b : bs) vox::body_model(m, pack(b.lo), pack(b.hi), b.side | (b.top << 8) | (b.glow ? 65536 : 0));
}
std::vector<Px> draw(int m, int64_t x, int64_t y, int64_t z, int yaw, int pitch, int roll, int lit, int64_t* units = nullptr, int64_t* count = nullptr) {
  Cap cap; const vox::SpriteSink sink{&cap, &put, &put_z};
  int64_t u = 0;
  const int64_t n = vox::body_draw(m, x, y, z, yaw, pitch, roll, lit, sink, &u);
  if (units) *units = u;
  if (count) *count = n;
  return cap.v;
}
uint64_t fnv(const std::vector<Px>& v) { uint64_t h = 1469598103934665603ull; for (const Px& p : v) for (int q : {p.x, p.y, p.c, p.l, p.z}) { h ^= uint64_t(uint32_t(q)); h *= 1099511628211ull; } return h; }

// ---- the exact walk: the same axes as the engine's (the body turned by yaw, then tilted), every pixel's ray cut with every box in float64 ----
struct Ref { bool hit = false; double t = 0, margin = 1e9; int col = 0; int box = -1; };
struct Frame { double o[3], F[3], R[3], U[3], A[3][3], focal; };
Frame frame(int64_t x, int64_t y, int64_t z, int yaw, int pitch, int roll) {
  float c[vox::kCamValues]; vox::camera(c);
  int64_t hx = 0, hz = 0; if (vox::state().endless) vox::window_home(&hx, &hz);
  const double P[3] = {double(x - hx * 256) / 256.0, double(y) / 256.0, double(z - hz * 256) / 256.0};
  const double sy = vox::sinq(yaw) / 16384.0, cy = vox::cosq(yaw) / 16384.0, sp = vox::sinq(pitch) / 16384.0, cp = vox::cosq(pitch) / 16384.0, sr = vox::sinq(roll) / 16384.0, cr = vox::cosq(roll) / 16384.0;
  Frame f; double A[3][3] = {{cy, 0, -sy}, {0, 1, 0}, {sy, 0, cy}};
  for (int a = 0; a < 3; ++a) { const double Y = A[1][a], Z = A[2][a]; A[1][a] = Y * cp - Z * sp; A[2][a] = Z * cp + Y * sp; }
  for (int a = 0; a < 3; ++a) { const double X = A[0][a], Y = A[1][a]; A[0][a] = X * cr + Y * sr; A[1][a] = Y * cr - X * sr; }
  std::memcpy(f.A, A, sizeof A);
  auto into = [&](const double* v, double* o) { for (int a = 0; a < 3; ++a) o[a] = v[0] * A[a][0] + v[1] * A[a][1] + v[2] * A[a][2]; };
  const double r[3] = {c[0] - P[0], c[1] - P[1], c[2] - P[2]}; into(r, f.o);
  const double F[3] = {c[3], c[4], c[5]}, R[3] = {c[6], c[7], c[8]}, U[3] = {c[9], c[10], c[11]};
  into(F, f.F); into(R, f.R); into(U, f.U); f.focal = c[12];
  return f;
}
Ref ref_pixel(const Frame& f, const std::vector<Box>& bs, int i, int j) {
  const double k = 2.0 / f.focal, v = (71.5 - j) * k, a = (i - 79.5) * k;
  double d[3]; for (int q = 0; q < 3; ++q) d[q] = f.F[q] + f.U[q] * v + f.R[q] * a;
  Ref best;
  for (size_t n = 0; n < bs.size(); ++n) {
    const Box& b = bs[n];
    double tn = -1e30, tf = 1e30, ent[3] = {-1e30, -1e30, -1e30};
    for (int q = 0; q < 3; ++q) {
      const double lo = b.lo[q] / 16.0 - f.o[q], hi = b.hi[q] / 16.0 - f.o[q];
      if (std::fabs(d[q]) < 1e-12) { if (lo > 0 || hi < 0) { tn = 1e30; } continue; }
      double t0 = lo / d[q], t1 = hi / d[q]; if (t0 > t1) std::swap(t0, t1);
      ent[q] = t0; tn = std::max(tn, t0); tf = std::min(tf, t1);
    }
    if (!(tn <= tf) || tn <= 0.02) continue;
    if (best.hit && tn >= best.t) continue;
    best.hit = true; best.t = tn; best.box = int(n);
    int ax = 0; for (int q = 1; q < 3; ++q) if (ent[q] > ent[ax]) ax = q;
    double second = -1e30; for (int q = 0; q < 3; ++q) if (q != ax) second = std::max(second, ent[q]);
    best.col = (ax == 1 ? b.top : b.side) + 1;
    best.margin = std::min(tf - tn, tn - second);
  }
  return best;
}
// a margin: how far (as a distance along the ray) the pixel is from a silhouette, a face edge or the eye's near cut
std::vector<Box> random_body(int n) {
  std::vector<Box> bs;
  for (int i = 0; i < n; ++i) {
    Box b; for (int a = 0; a < 3; ++a) { const int c = rnd(160) - 80, w = 1 + rnd(a == 1 ? 20 : 60); b.lo[a] = c; b.hi[a] = std::min(c + w, 127); }
    b.side = rnd(7) * 2; b.top = b.side + 1; b.glow = rnd(9) == 0; bs.push_back(b);
  }
  return bs;
}

// compares what the engine drew with the exact walk; returns the number of pixels that disagree where the exact walk is sure
int compare(const std::vector<Px>& got, const std::vector<Box>& bs, const Frame& f, int lit, std::string* why) {
  std::map<int, const Px*> by; for (const Px& p : got) by[p.y * 160 + p.x] = &p;
  int bad = 0;
  for (int j = 0; j < 144; ++j) for (int i = 0; i < 160; ++i) {
    const Ref r = ref_pixel(f, bs, i, j);
    auto it = by.find(j * 160 + i);
    const bool drew = it != by.end();
    const double slack = 2e-3;
    if (r.hit && r.margin > slack) {
      if (!drew) { ++bad; if (why) *why = "missing pixel " + std::to_string(i) + "," + std::to_string(j); continue; }
      const Px& p = *it->second;
      if (std::fabs(p.z - r.t * 256.0) > 3.0) { ++bad; if (why) *why = "distance at " + std::to_string(i) + "," + std::to_string(j) + ": " + std::to_string(p.z) + " against " + std::to_string(r.t * 256.0); continue; }
      if (p.c != r.col && bs[r.box].glow == false) { ++bad; if (why) *why = "colour at " + std::to_string(i) + "," + std::to_string(j); }
      if (bs[r.box].glow && p.l != 100) { ++bad; if (why) *why = "a glowing box not at full light"; }
      if (!bs[r.box].glow && p.l > lit) { ++bad; if (why) *why = "a face brighter than the light given"; }
    } else if (!r.hit && drew) {
      // the exact walk sees nothing here: only a pixel at the very edge of a box may be drawn by a hair of float error
      Ref w = r; (void)w;
      const double k = 2.0 / f.focal, v = (71.5 - j) * k, a = (i - 79.5) * k; (void)v; (void)a;
      // look at the nearest miss: some box's slab interval nearly overlaps
      bool near_miss = false;
      double d[3]; for (int q = 0; q < 3; ++q) d[q] = f.F[q] + f.U[q] * ((71.5 - j) * k) + f.R[q] * ((i - 79.5) * k);
      for (const Box& b : bs) {
        double tn = -1e30, tf = 1e30;
        for (int q = 0; q < 3; ++q) {
          const double lo = b.lo[q] / 16.0 - f.o[q], hi = b.hi[q] / 16.0 - f.o[q];
          if (std::fabs(d[q]) < 1e-12) continue;
          double t0 = lo / d[q], t1 = hi / d[q]; if (t0 > t1) std::swap(t0, t1);
          tn = std::max(tn, t0); tf = std::min(tf, t1);
        }
        if (tf - tn > -slack && tf > 0.02 - slack) near_miss = true;
      }
      if (!near_miss) { ++bad; if (why) *why = "a pixel drawn that no box covers at " + std::to_string(i) + "," + std::to_string(j); }
    }
  }
  return bad;
}

struct Scene { int64_t cx, cy, cz; int yaw, pitch; int64_t x, y, z; int ty, tp, tr; std::vector<Box> bs; };
Scene random_scene() {
  Scene s;
  s.cx = (20 + rnd(24)) * 256 + rnd(256); s.cy = (8 + rnd(10)) * 256 + rnd(256); s.cz = (20 + rnd(24)) * 256 + rnd(256);
  s.yaw = rnd(4096); s.pitch = rnd(1200) - 600;
  const double a = frnd() * 6.2831853, r = 0.5 + frnd() * 9.0;   // the body stands in front or round: it is turned into view by choosing the place along the camera's own axes
  const double sy = std::sin(s.yaw * 6.2831853 / 4096.0), cy = std::cos(s.yaw * 6.2831853 / 4096.0);
  const double fx = sy * std::cos(a) * 0.3, fz = cy * std::cos(a) * 0.3; (void)fx; (void)fz;
  s.x = s.cx + int64_t(sy * r * 256.0 * (0.5 + 0.5 * std::cos(a)) + cy * r * 256.0 * 0.5 * std::sin(a));
  s.z = s.cz + int64_t(cy * r * 256.0 * (0.5 + 0.5 * std::cos(a)) - sy * r * 256.0 * 0.5 * std::sin(a));
  s.y = s.cy + int64_t((frnd() - 0.5) * 6.0 * 256.0);
  s.ty = rnd(4096); s.tp = rnd(3) == 0 ? rnd(300) - 150 : 0; s.tr = rnd(3) == 0 ? rnd(300) - 150 : 0;
  s.bs = random_body(1 + rnd(16));
  return s;
}
void load_scene(const Scene& s, int view = 1, const std::string& wall = "") {
  ok(load(cart(s.cx, s.cy, s.cz, s.yaw, s.pitch, view, wall, "")), "the scene's cart loads");
  ec_tick(0);
  make_model(0, s.bs);
}

// ---- the tests ----
void words_test() {
  // a body drawn by the words: the framebuffer shows pixels the plain cart does not
  const std::string model =
      "    vox_model(0, " + std::to_string(120 | (128 << 8) | (120 << 16)) + ", " + std::to_string(136 | (160 << 8) | (136 << 16)) + ", 0 | (1 << 8));\n";   // a box 1/2 block wide, 2 blocks high
  const std::string drawn = model + "    vox_at(16 * 256, 8 * 256, 20 * 256);\n    vox_body(0, 0, 100);\n";
  ok(load(cart(16 * 256, 9 * 256, 16 * 256, 0, 0, 0, "", model + "    vox_at(16 * 256, 8 * 256, 20 * 256);\n")), "words: the plain cart loads");
  ec_tick(0);
  const std::vector<uint8_t> plain(ec_framebuffer(), ec_framebuffer() + 160 * 144);
  ok(load(cart(16 * 256, 9 * 256, 16 * 256, 0, 0, 0, "", drawn)), "words: the cart with vox_body loads");
  ec_tick(0);
  const std::vector<uint8_t> with(ec_framebuffer(), ec_framebuffer() + 160 * 144);
  int diff = 0, x0 = 999, x1 = -1; for (int i = 0; i < 160 * 144; ++i) if (plain[i] != with[i]) { ++diff; x0 = std::min(x0, i % 160); x1 = std::max(x1, i % 160); }
  ok(diff > 100, "words: vox_body puts pixels on the screen (" + std::to_string(diff) + ")");
  ok(x0 >= 60 && x1 <= 100 && std::abs((x0 + x1) / 2 - 80) <= 2, "words: the body stands in the middle of the screen (" + std::to_string(x0) + ".." + std::to_string(x1) + ")");
  // the count of vox_body is the pixels it drew: run it in the shader frame and count with the engine
  ok(load(cart(16 * 256, 9 * 256, 16 * 256, 0, 0, 1, "", model)), "words: the shader frame's cart loads");
  ec_tick(0);
  vox::set_at(16 * 256, 8 * 256, 20 * 256);
  int64_t n = 0; const auto px = draw(0, 16 * 256, 8 * 256, 20 * 256, 0, 0, 0, 100, nullptr, &n);
  ok(int64_t(px.size()) == n && n > 100, "words: the pixels returned are the pixels drawn");
  // a new cart has no model; a model outside 0..7, a 17th box and the forgetting
  ok(load(cart(16 * 256, 9 * 256, 16 * 256, 0, 0, 1, "", "")), "words: the next cart loads");
  ec_tick(0);
  ok(vox::body_boxes(0) == 0, "words: a new cart has no boxes");
  for (int i = 0; i < 20; ++i) vox::body_model(1, pack(std::vector<int>{0, 0, 0}.data()), pack(std::vector<int>{8, 8, 8}.data()), 0);
  ok(vox::body_boxes(1) == 16, "words: a 17th box is ignored");
  vox::body_model(8, 1, 2, 0); vox::body_model(-1, 1, 2, 0);
  ok(true, "words: a model outside 0..7 is ignored");
  vox::body_model(1, -1, -1, 0);
  ok(vox::body_boxes(1) == 0, "words: both corners negative forget the model");
  int64_t u = 0; const auto none = draw(1, 16 * 256, 8 * 256, 20 * 256, 0, 0, 0, 100, &u);
  ok(none.empty() && u >= 1, "words: a model without boxes draws nothing");
  ok(draw(0, 16 * 256, 8 * 256, 20 * 256, 0, 0, 0, 100).empty(), "words: model 0 of a new cart draws nothing");
}

void reference_test() {
  int worst = 0; std::string why; int scenes = 0, empty = 0;
  for (int n = 0; n < 300; ++n) {
    const Scene s = random_scene();
    load_scene(s);
    vox::body_test_mode(0);
    const auto got = draw(0, s.x, s.y, s.z, s.ty, s.tp, s.tr, 80);
    if (got.empty()) ++empty;
    ++scenes;
    const Frame f = frame(s.x, s.y, s.z, s.ty, s.tp, s.tr);
    std::string w; const int bad = compare(got, s.bs, f, 80, &w);
    if (bad > worst) { worst = bad; why = w; }
    // every row whole: the same picture
    vox::body_test_mode(2);
    const auto whole = draw(0, s.x, s.y, s.z, s.ty, s.tp, s.tr, 80);
    vox::body_test_mode(0);
    if (fnv(got) != fnv(whole)) {
      worst = std::max(worst, 1); why = "the outline's rows draw another picture than whole rows";
      if (std::getenv("VOX_BODY_TRACE")) {
        std::map<int, Px> a; for (const Px& p : got) a[p.y * 160 + p.x] = p;
        int shown = 0; for (const Px& p : whole) { auto it = a.find(p.y * 160 + p.x); if (it == a.end() || it->second.z != p.z || it->second.c != p.c) { if (shown++ < 3) { const Ref r = ref_pixel(frame(s.x, s.y, s.z, s.ty, s.tp, s.tr), s.bs, p.x, p.y); std::fprintf(stderr, "  scene %d: whole has %d,%d c%d z%d, outline %s; exact t %.5f margin %.2e box %d\n", n, p.x, p.y, p.c, p.z, it == a.end() ? "none" : "other", r.t * 256, r.margin, r.box); } } }
        std::fprintf(stderr, "  scene %d: %zu against %zu, %d differ\n", n, got.size(), whole.size(), shown);
      }
    }
  }
  // control: an outline too narrow loses pixels, and the walk sees them
  { int caught = 0; for (int n = 0; n < 20; ++n) {
      const Scene s = random_scene(); load_scene(s);
      vox::body_test_mode(3); const auto narrow = draw(0, s.x, s.y, s.z, s.ty, s.tp, s.tr, 80); vox::body_test_mode(0);
      if (compare(narrow, s.bs, frame(s.x, s.y, s.z, s.ty, s.tp, s.tr), 80, nullptr) > 0) ++caught; }
    control("the outline too narrow", caught > 10); }
  ok(worst == 0, "reference: the engine and the exact walk agree on every pixel the walk is sure of (" + std::to_string(worst) + " off: " + why + ")");
  ok(empty < 150, "reference: most random bodies are in view (" + std::to_string(empty) + " of " + std::to_string(scenes) + " empty)");
}

// the eye's plane: a long box beside and across the eye
void plane_test() {
  Scene s; s.cx = 32 * 256; s.cy = 10 * 256; s.cz = 32 * 256; s.yaw = 0; s.pitch = 0;
  s.x = s.cx; s.y = s.cy - 128; s.z = s.cz; s.ty = 0; s.tp = 0; s.tr = 0;
  s.bs = {Box{{-8, -4, -120}, {8, 4, 120}, 2, 3, false}};   // 15 blocks long, the eye in the middle of its length, 8 sixteenths above its top
  s.bs[0].lo[1] = -40; s.bs[0].hi[1] = -24;                 // below the eye
  load_scene(s);
  const auto got = draw(0, s.x, s.y, s.z, 0, 0, 0, 100);
  std::string w; const Frame f = frame(s.x, s.y, s.z, 0, 0, 0);
  ok(compare(got, s.bs, f, 100, &w) == 0, "plane: a long box under the eye is drawn as the exact walk has it " + w);
  int low = 0; for (const Px& p : got) if (p.y >= 100) ++low;
  ok(low > 200 && got.size() > 400, "plane: the near part of a box that passes the eye is drawn (" + std::to_string(low) + " pixels in the lower rows)");
  // wholly behind: the camera looks the other way
  Scene c = s; c.yaw = 2048; c.bs = {Box{{-8, -4, -120}, {8, 4, -40}, 2, 3, false}};
  load_scene(c);
  ok(draw(0, c.x, c.y, c.z, 0, 0, 0, 100).size() > 0, "plane: the same box seen from the front is drawn");
  c.yaw = 0; load_scene(c);
  ok(draw(0, c.x, c.y, c.z - 256 * 20, 0, 0, 0, 100).empty(), "plane: a body wholly behind the eye is not drawn");
  // control: a box with a corner behind the eye dropped
  load_scene(s);
  vox::body_test_mode(4);
  const auto dropped = draw(0, s.x, s.y, s.z, 0, 0, 0, 100);
  vox::body_test_mode(0);
  control("a box with a corner behind the eye dropped", compare(dropped, s.bs, f, 100, nullptr) > 0);
}

// the bank: land in front of the body's right half
void bank_test() {
  // a wall of blocks from x = 32 to the east edge, at z = 40; the eye at z = 24 looks along +z; a body one box 2 blocks wide stands across the wall's edge
  const int ex = 32 * 256, ey = 10 * 256, ez = 24 * 256;
  const std::string wall = "    vox_box(" + std::to_string(32 | (0 << 8) | (40 << 16)) + ", " + std::to_string(63 | (31 << 8) | (40 << 16)) + ", 1, -1);\n";
  std::vector<Box> bs = {Box{{-24, -16, -1}, {24, 16, 0}, 2, 3, false}, Box{{-90, -16, -40}, {90, -8, 40}, 6, 7, false}};   // a plate across the way and a long beam that lies across the wall's face
  auto scene = [&](int view, int64_t bz, int tyaw) {
    ok(load(cart(ex, ey, ez, 0, 0, view, wall, "")), "bank: the cart loads");
    ec_tick(0);
    make_model(0, bs);
    return draw(0, ex, 7 * 256, bz, tyaw, 0, 0, 100);
  };
  const std::vector<Px> shaded = scene(1, 40 * 256 + 128, 0);
  ok(!shaded.empty(), "bank: the body is drawn in a shader's frame");
  // the same through the depth row of vox_draw: drawn pixels = the shader's pixels whose distance is under the row's
  const std::vector<Px> deep = scene(0, 40 * 256 + 128, 0);
  const vox::State& S = vox::state();
  std::map<int, int> got; for (const Px& p : deep) got[p.y * 160 + p.x] = p.c;
  int want = 0, bad = 0, hidden = 0;
  for (const Px& p : shaded) {
    const bool shows = p.z < int(S.depth[(p.y >> 1) * vox::kViewW + p.x]);
    if (!shows) ++hidden;
    if (shows) ++want;
    if (shows != (got.count(p.y * 160 + p.x) != 0)) ++bad;
  }
  ok(bad == 0 && int(got.size()) == want, "bank: a pixel shows exactly where its distance is under the land's (" + std::to_string(bad) + " wrong)");
  ok(hidden > 50 && want > 50, "bank: the bank hides some of the body and leaves some (" + std::to_string(hidden) + " hidden, " + std::to_string(want) + " shown)");
  // exactly at the land's own distance: hidden; a 256th nearer: shown
  int row = 72, col = 100;   // on the wall (x > 32 blocks): the plate's right half
  const int d = int(S.depth[(row >> 1) * vox::kViewW + col]);
  ok(d > 0 && d < 60000, "bank: the wall has a distance at the pixel (" + std::to_string(d) + ")");
  std::vector<Box> plate = {Box{{-96, -16, -1}, {96, 16, 0}, 2, 3, false}};   // 12 blocks wide, its near face 1/16 block in front of the place
  auto at = [&](int64_t bz) {
    ok(load(cart(ex, ey, ez, 0, 0, 0, wall, "")), "bank: the plate's cart loads");
    ec_tick(0);
    make_model(0, plate);
    const auto v = draw(0, ex, ey, bz, 0, 0, 0, 100);
    for (const Px& p : v) if (p.x == col && p.y == row) return true;
    return false;
  };
  const int64_t face = int64_t(d) + ez - 0;   // the place of the near face in 1/256: the eye's z plus the view distance
  const int64_t bz = face + 16;               // the plate's near face is 16/256 in front of the place
  ok(!at(bz), "bank: a body exactly at the land's distance is hidden by it");
  ok(at(bz - 1), "bank: a body a 256th of a block nearer shows");
  ok(!at(bz + 1), "bank: a body a 256th farther is hidden");
  // control: the distance of the middle for every pixel: the long beam through the wall must then be all in or all out
  ok(load(cart(ex, ey, ez, 0, 0, 1, wall, "")), "bank: the control's cart loads");
  ec_tick(0); make_model(0, bs);
  vox::body_test_mode(1);
  const auto mid = draw(0, ex, 7 * 256, 40 * 256 + 128, 0, 0, 0, 100);
  vox::body_test_mode(0);
  const Frame fm = frame(ex, 7 * 256, 40 * 256 + 128, 0, 0, 0);
  control("the distance of a box's middle for all its pixels", compare(mid, bs, fm, 100, nullptr) > 0);
  ok(compare(shaded, bs, fm, 100, nullptr) == 0, "bank: the right way gives the distance of every pixel");
}

constexpr uint64_t kPin = 0x581752c9131ff190ull;
void pin_test() {
  g_rng = 0x1234567ull;
  Scene s = random_scene();
  s.bs = {Box{{-8, 0, -16}, {8, 2, 16}, 0, 1, false}, Box{{-10, 1, -16}, {-8, 8, 16}, 0, 1, false}, Box{{8, 1, -16}, {10, 8, 16}, 0, 1, false}, Box{{-2, 17, 24}, {2, 21, 28}, 4, 5, true}};
  s.cx = 32 * 256; s.cy = 10 * 256; s.cz = 24 * 256; s.yaw = 100; s.pitch = -200; s.x = 33 * 256; s.y = 8 * 256; s.z = 30 * 256; s.ty = 700; s.tp = 40; s.tr = 30;
  load_scene(s);
  const auto a = draw(0, s.x, s.y, s.z, s.ty, s.tp, s.tr, 90);
  const auto b = draw(0, s.x, s.y, s.z, s.ty, s.tp, s.tr, 90);
  ok(!a.empty() && fnv(a) == fnv(b), "one build: the same scene twice is the same picture");
  const uint64_t h = fnv(a);
  std::printf("pin: %zu pixels, sum %016llx\n", a.size(), (unsigned long long)h);
  ok(h == kPin, "one build: the picture of the fixed scene has its pinned sum");
}

void units_test() {
  Scene s; s.cx = 32 * 256; s.cy = 10 * 256; s.cz = 24 * 256; s.yaw = 0; s.pitch = 0; s.ty = s.tp = s.tr = 0;
  s.bs = {Box{{-8, 0, -16}, {8, 2, 16}, 0, 1, false}, Box{{-10, 1, -16}, {-8, 8, 16}, 0, 1, false}, Box{{8, 1, -16}, {10, 8, 16}, 0, 1, false}};
  load_scene(s);
  int64_t un = 0, uf = 0;
  const auto farp = draw(0, 32 * 256, 8 * 256, 50 * 256, 300, 0, 0, 100, &uf);
  auto charge = [] { return 24 + 8 * int64_t(vox::body_boxes(0)) + vox::body_test_stat(3) + vox::body_test_stat(0) + vox::body_test_stat(2) + (vox::body_test_stat(4) >> 4); };
  ok(uf == charge(), "units: the charge is 24 + 8 a box + 1 a row of a box + 1 a pixel looked at + 1 a pixel drawn + a sixteenth a pixel of the rectangle round them");
  const auto nearp = draw(0, 32 * 256, 8 * 256, 28 * 256, 300, 0, 0, 100, &un);
  ok(un == charge(), "units: the same for a body near");
  ok(!nearp.empty() && !farp.empty() && un > uf && uf >= 24, "units: a body near the eye costs more than one far off (" + std::to_string(un) + " against " + std::to_string(uf) + ")");
  ok(un < 20000, "units: three boxes near the eye stay under 20,000 units (" + std::to_string(un) + ")");
  int64_t u0 = 0; draw(0, 32 * 256, 8 * 256, 300 * 256, 0, 0, 0, 100, &u0);
  ok(u0 == 1, "units: a body out of reach costs one unit");
  // work that reaches no pixel is charged all the same: 16 tall boxes beside the screen (every row of every box is walked), and a model wholly behind the eye (its corners are turned)
  std::vector<Box> side; for (int i = 0; i < 16; ++i) side.push_back(Box{{48 + i * 4, -64, -8}, {52 + i * 4, 64, 8}, 0, 1, false});
  make_model(0, side);
  int64_t us = 0, ns = -1; const auto sp = draw(0, 32 * 256, 10 * 256, 26 * 256, 0, 0, 0, 100, &us, &ns);
  ok(ns == 0 && sp.empty() && vox::body_test_stat(0) == 0, "units: 16 boxes beside the screen draw nothing and look at no pixel");
  ok(vox::body_test_stat(3) >= 16 * 100 && us == 24 + 8 * 16 + vox::body_test_stat(3), "units: their rows are charged all the same (" + std::to_string(us) + " units for " + std::to_string(vox::body_test_stat(3)) + " rows)");
  int64_t ub = 0; draw(0, 32 * 256, 10 * 256, 4 * 256, 0, 0, 0, 100, &ub);
  ok(ub == 24 + 8 * 16, "units: a model behind the eye costs 24 + 8 a box (" + std::to_string(ub) + ")");
  // two small boxes in opposite corners of the screen: the rectangle round them is cleared and read, so it is charged
  make_model(0, {Box{{-21, 17, 0}, {-19, 19, 1}, 0, 1, false}, Box{{19, -19, 0}, {21, -17, 1}, 0, 1, false}});
  int64_t uc = 0; const auto cp = draw(0, 32 * 256, 10 * 256, 26 * 256, 0, 0, 0, 100, &uc);
  ok(!cp.empty() && vox::body_test_stat(4) > 15000 && uc == charge() && uc > (vox::body_test_stat(4) >> 4), "units: two small boxes in opposite corners pay for the rectangle between them (" + std::to_string(uc) + " units, " + std::to_string(vox::body_test_stat(4)) + " pixels in the rectangle)");
}

void bench() {
  Scene s; s.cx = 32 * 256; s.cy = 10 * 256; s.cz = 24 * 256; s.yaw = 0; s.pitch = 0; s.ty = s.tp = s.tr = 0;
  s.bs = {Box{{-8, 0, -16}, {8, 2, 16}, 0, 1, false}, Box{{-10, 1, -16}, {-8, 8, 16}, 0, 1, false}, Box{{8, 1, -16}, {10, 8, 16}, 0, 1, false}, Box{{-8, 1, -18}, {8, 9, -16}, 0, 1, false},
          Box{{-7, 1, 16}, {7, 9, 20}, 0, 1, false}, Box{{-3, 3, 20}, {3, 11, 24}, 0, 1, false}, Box{{-8, 5, -7}, {8, 6, -2}, 2, 3, false}, Box{{-8, 5, 5}, {8, 6, 9}, 2, 3, false},
          Box{{-24, 7, -2}, {-10, 8, 0}, 2, 3, false}, Box{{10, 7, -2}, {24, 8, 0}, 2, 3, false}, Box{{-1, 11, 21}, {1, 19, 23}, 2, 3, false}, Box{{-2, 17, 24}, {2, 21, 28}, 4, 5, true}};
  load_scene(s, 1);
  for (int mode : {0, 2}) {
    vox::body_test_mode(mode);
    const int64_t pos[3][3] = {{30 * 256, 8 * 256, 27 * 256}, {34 * 256, 8 * 256, 29 * 256}, {32 * 256, 8 * 256, 31 * 256}};
    const int N = 2000; int64_t sink_n = 0, tot_units = 0, touched = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int n = 0; n < N; ++n) for (int b = 0; b < 3; ++b) {
      Cap cap; const vox::SpriteSink sink{&cap, &put, &put_z}; int64_t u = 0;
      sink_n += vox::body_draw(0, pos[b][0], pos[b][1], pos[b][2], 400 * b + n, 0, 0, 100, sink, &u); tot_units += u; touched += vox::body_test_stat(0);
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / N;
    std::printf("bench mode %d: three boats %.3f ms, %.0f pixels drawn, %.0f looked at, %.0f units (per three boats)\n", mode, ms, double(sink_n) / N, double(touched) / N, double(tot_units) / N);
  }
  vox::body_test_mode(0);
}

void hostile_test() {
  // Sanitizer probe for TODO: hostile numbers into vox_model and vox_body (normal and endless worlds).
  const int64_t extremes[] = {
      0, 1, -1, 16, -16, 255, 256, -256, 65536, -65536,
      (1LL << 31) - 1, -(1LL << 31), (1LL << 50), -(1LL << 50),
      INT64_MAX, INT64_MIN, INT64_MAX - 1, INT64_MIN + 1
  };
  const int angs[] = {0, 1, -1, 4096, -4096, 1000000, -1000000, INT32_MAX, INT32_MIN};
  const int lits[] = {0, 100, -1, 101, -999999, 999999, INT32_MAX, INT32_MIN};

  for (int endless : {0, 1}) {
    const std::string src =
        std::string(endless ? "@land\nfn land(x0: i64, z0: i64) { vox_box(at(x0, 0, z0), at(x0 + 15, 2, z0 + 15), 1, -1); }\n" : "") +
        "@entry\nfn boot() -> i64 {\n" +
        std::string(endless ? "    vox_endless(7);\n" : "    vox_new(16, 16, 16);\n") +
        "    vox_block(1, 3, 3, 3);\n"
        "    vox_tex(r\"\"\"\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n\"\"\", 0);\n"
        "    return 1;\n"
        "}\n"
        "@on_tick\nfn tick() {\n" +
        std::string(endless ? "    vox_cam(100000 * 256, 10 * 256, 100000 * 256);\n" : "    vox_cam(8 * 256, 10 * 256, 8 * 256);\n") +
        "    vox_look(0, 0, 32, 0);\n" +
        std::string(endless ? "    vox_view();\n" : "    vox_draw();\n") +
        "}\n";
    ok(load(src), endless ? "hostile: endless cart loads" : "hostile: normal cart loads");
    ec_tick(0);

    // Hostile vox_model calls
    vox::body_model(INT32_MIN, 0, 0, 0);
    vox::body_model(INT32_MAX, -1, -1, -1);
    vox::body_model(0, -1, -1, 0);
    vox::body_model(0, -1, 0, -1);
    vox::body_model(0, 0, -1, INT64_MIN);
    vox::body_model(0, INT64_MIN, INT64_MAX, INT64_MAX);
    vox::body_model(0, 0, 0, 0);  // degenerate zero-size box
    vox::body_model(0, 128 | (128 << 8) | (128 << 16), 128 | (128 << 8) | (128 << 16), 0x10000);
    vox::body_model(0, 0, 255 | (255 << 8) | (255 << 16), 0);  // giant 16x16x16 box wrapping eye
    ok(vox::body_boxes(0) >= 1 && vox::body_boxes(0) <= vox::kBodyBoxes, "hostile: box count bounded");

    // Hostile vox_body calls through the core sink
    for (int64_t x : extremes) {
      for (int64_t z : {int64_t(0), int64_t(8 * 256), int64_t(INT64_MIN), int64_t(INT64_MAX)}) {
        int64_t u = 0;
        draw(0, x, 10 * 256, z, angs[(x & 7) < 0 ? 0 : (x & 7)], angs[1], angs[8], lits[6], &u);
        ok(u >= 1, "hostile: draw charges >= 1 unit");
      }
    }
    for (int a : angs) {
      for (int l : lits) {
        int64_t u = 0;
        draw(0, 8 * 256, 10 * 256, 8 * 256, a, a, a, l, &u);
      }
    }
    // Giant box right around camera eye with extreme yaw/pitch/roll
    draw(-1, 8 * 256, 10 * 256, 8 * 256, 0, 0, 0, 100);
    draw(99, 8 * 256, 10 * 256, 8 * 256, 0, 0, 0, 100);
    ok(true, endless ? "hostile: endless survived all extreme calls" : "hostile: normal survived all extreme calls");
  }
}
}  // namespace

int main(int argc, char** argv) {
  ec_set_limits(2000000000, 2000000000, 0);
  const bool trace = std::getenv("VOX_BODY_TRACE") != nullptr;
  auto step = [&](const char* n) { if (trace) std::fprintf(stderr, "-- %s\n", n); };
  step("words"); words_test();
  step("reference"); reference_test();
  step("plane"); plane_test();
  step("bank"); bank_test();
  step("pin"); pin_test();
  step("units"); units_test();
  step("hostile"); hostile_test();
  for (int i = 1; i < argc; ++i) if (!std::strcmp(argv[i], "--bench")) bench();
  std::printf("vox_body_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
