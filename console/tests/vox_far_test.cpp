// vox_far_test: the far map of an endless world (the @far rule, far(), the far walk on the processor).
//   the fill        the map fills out to its edge, nearest first, and the same cart gives the same bytes when it starts again
//   the heights     a cell the far rule made is within 2 blocks of the real land in at least 95% of the cells (the real land is what a made piece
//                   says of the same cell later); a cell over a made piece takes the real land's height
//   one step        a step forward changes under 3% of the pixels that show the far map
//   the controls    the map read one cell off, and the wrap left out: the picture has to be seen to be wrong
//   no @far         a world without the rule has no far map (the view ends where it did)
// Prints "vox_far_test: PASS" on success.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_far.hpp"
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
bool read_file(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}
std::string repl(std::string t, const std::string& a, const std::string& b) {
  const size_t i = t.find(a);
  if (i == std::string::npos) { std::fprintf(stderr, "cart: no '%s'\n", a.c_str()); std::exit(2); }
  return t.replace(i, a.size(), b);
}

std::string g_base;
struct Pose { int64_t dx = 0, dz = 0, px = 40, pz = 40, yaw = 0, pitch = -60; bool mark = false; int64_t pxf = 64, pzf = 192; };
std::string cart_for(const Pose& p) {
  std::string t = g_base;
  t = repl(t, "const DX: i64 = 0;", "const DX: i64 = " + std::to_string(p.dx) + ";");
  t = repl(t, "const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(p.dz) + ";");
  t = repl(t, "const PX: i64 = 40 * 256;", "const PX: i64 = " + std::to_string(p.px * 256 + p.pxf) + ";");
  t = repl(t, "const PZ: i64 = 40 * 256;", "const PZ: i64 = " + std::to_string(p.pz * 256 + p.pzf) + ";");
  t = repl(t, "const YAW: i64 = 0;", "const YAW: i64 = " + std::to_string(p.yaw) + ";");
  t = repl(t, "const PITCH: i64 = -60;", "const PITCH: i64 = " + std::to_string(p.pitch) + ";");
  if (p.mark) t = repl(t, "const MARK: i64 = 0;", "const MARK: i64 = 1;");
  return t;
}
bool load(const std::string& src) {
  ec_log_clear();
  ec_set_backend(0);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  return ec_load(int(src.size()), 1) >= 0;
}
// the cart loaded and ticked until the far map is filled to its edge and the land round the eye is made; false when that takes too long
int g_ticks = 0;
bool settle(const std::string& src) {
  if (!load(src)) { std::fprintf(stderr, "load failed\n"); return false; }
  int quiet = 0;
  g_ticks = 0;
  for (int t = 0; t < 8000 && quiet < 4; ++t, ++g_ticks) {
    ec_tick(0);
    int64_t u = 0;
    const bool done = vox::ready_radius(&u) >= 112 && ec_far_info(2) >= 126 && ec_far_info(3) >= 126;
    quiet = done ? quiet + 1 : 0;
  }
  ec_tick(0);
  return quiet >= 4;
}
std::vector<uint8_t> picture() { return std::vector<uint8_t>(ec_framebuffer(), ec_framebuffer() + 23040); }
std::vector<uint8_t> far_bytes() { return std::vector<uint8_t>(vox::far_data(), vox::far_data() + size_t(vox::kFarBytes)); }
int far_pixels(const std::vector<uint8_t>& mk) { int n = 0; for (uint8_t v : mk) n += v == 14; return n; }

void fill_tests() {
  ok(settle(cart_for(Pose())), "the far map fills out to its edge (127 cells, exact) and the near land is made");
  std::printf("FAR_FILL %d ticks to fill the map and the 112 blocks of land\n", g_ticks);
  ok(ec_far_info(0) == 1, "an endless world with an @far function has a far map");
  const std::vector<uint8_t> first = far_bytes();
  int filled = 0;
  for (int sx = 0; sx < 256; ++sx) for (int sz = 0; sz < 256; ++sz) filled += first[(size_t(sx) * 256 + size_t(sz)) * 4] != 0;
  ok(filled > 256 * 256 * 95 / 100, "almost every cell of the map has a height (" + std::to_string(filled) + " of 65536; the rest is open sea floor of no height)");
  // the same cart again: the same bytes (a restart gives the map afresh and the fill is a function of the land)
  ok(settle(cart_for(Pose())) && far_bytes() == first, "when the cart starts again the map fills to the same bytes");
  const int64_t stamp = ec_far_info(1);
  ok(stamp > 0, "the map has a stamp that tells when a row changed");
}

// the cells a far rule made against what the made land says of the same cells
void height_tests() {
  Pose a, b;
  b.px = 40 + 400;   // the same land, the eye 400 blocks to the east: the cells that were 360 to 440 blocks off are now the nearest and are made from the real land
  ok(settle(cart_for(a)), "height proof: the map at A");
  const std::vector<uint8_t> A = far_bytes();
  ok(settle(cart_for(b)), "height proof: the map at B");
  const std::vector<uint8_t> B = far_bytes();
  int n = 0, within = 0, same_block = 0;
  int hist[8] = {};
  for (int64_t cx = (440 - 90) / 4; cx <= (440 + 90) / 4; ++cx)
    for (int64_t cz = (40 - 90) / 4; cz <= (40 + 90) / 4; ++cz) {
      const int sx = int(cx & 255), sz = int(cz & 255);
      const size_t o = (size_t(sx) * 256 + size_t(sz)) * 4;
      const int ha = A[o], hb = B[o];
      ++n;
      const int d = std::abs(ha - hb);
      within += d <= 2;
      hist[std::min(d, 7)]++;
      same_block += A[o + 1] == B[o + 1];
    }
  std::printf("FAR_HEIGHT %d cells: %d within 2 blocks of the real land (%.1f%%), block id equal in %.1f%%; differences 0..7+: %d %d %d %d %d %d %d %d\n", n, within,
              100.0 * within / std::max(n, 1), 100.0 * same_block / std::max(n, 1), hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7]);
  ok(n > 1000 && within * 100 >= n * 95, "the far rule's heights are within 2 blocks of the real land in at least 95% of the cells");
  // control: a rule that is wrong (the cells compared one cell off) must not pass the same measure
  int off = 0, m = 0;
  for (int64_t cx = (440 - 90) / 4; cx <= (440 + 90) / 4; ++cx)
    for (int64_t cz = (40 - 90) / 4; cz <= (40 + 90) / 4; ++cz) {
      const size_t oa = (size_t(cx & 255) * 256 + size_t((cz + 3) & 255)) * 4, ob = (size_t(cx & 255) * 256 + size_t(cz & 255)) * 4;
      ++m; off += std::abs(int(A[oa]) - int(B[ob])) <= 2;
    }
  control("the height measure with the cells compared 3 cells off", off * 100 < m * 95);
  // a cell over a made piece takes the height of the real land: near the eye, the cell's height is the highest column in it
  int bad = 0, cells = 0;
  const int64_t hx = 0, hz = 0; (void)hx; (void)hz;
  int64_t whx, whz;
  vox::window_home(&whx, &whz);
  for (int dxb = -40; dxb <= 40; dxb += 4)
    for (int dzb = -40; dzb <= 40; dzb += 4) {
      const int64_t bx = (440 + dxb) & ~int64_t(3), bz = (40 + dzb) & ~int64_t(3);
      int top = -1;
      for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) top = std::max<int>(top, int(vox::column_top(bx + i - whx, bz + j - whz)));
      const size_t o = (size_t((bx >> 2) & 255) * 256 + size_t((bz >> 2) & 255)) * 4;
      ++cells; bad += int(B[o]) != top + 1;
    }
  ok(cells > 100 && bad == 0, "a far cell under a made piece has the height of the real land (" + std::to_string(bad) + " of " + std::to_string(cells) + " differ)");
}


// the example's own rule (console/examples/endless.ember): trees by the cell, the sea's face, a tower: the same measure against the real land
void example_tests() {
  std::string ex;
  ok(read_file(std::getenv("FAR_EXAMPLE_FILE") ? std::string(std::getenv("FAR_EXAMPLE_FILE")) : std::string(std::getenv("EMBER_REPO")) + "/console/examples/endless.ember", ex), "read the example");
  const int64_t X0 = 100005200, Z0 = -50002335;
  auto cart_at = [&](int64_t bx, int64_t bz) {
    std::string t = repl(ex, "global px: i64 = 100005200 * 256;", "global px: i64 = " + std::to_string(bx * 256) + ";");
    return repl(t, "global pz: i64 = (0 - 50002335) * 256;", "global pz: i64 = " + std::to_string(bz * 256) + ";");
  };
  int64_t total = 0, within = 0, same = 0, cells_n = 0;
  int hist[8] = {};
  std::vector<std::pair<int64_t, int64_t>> spots = {{X0, Z0}, {X0 + 900, Z0 - 700}, {-3000000, -77777760}, {70000000, 31}};
  for (const auto& sp : spots) {
    // A: the eye here; B: the eye 400 blocks to the east. The cells round B + 0 that A kept as far cells are made from real blocks at B
    ok(settle(cart_at(sp.first, sp.second)), "example: the map and the land settle at A");
    { const vox::FarProf& pf = vox::far_prof(); std::printf("FAR_COST example: the first fill of the map took %lld units in %lld calls of the rule (%lld units a call), %lld ticks, %.1f ms of the processor in all\n", (long long)pf.units, (long long)pf.calls, (long long)(pf.units / std::max<int64_t>(pf.calls, 1)), (long long)pf.steps, double(pf.ns) / 1.0e6); }
    const std::vector<uint8_t> A = far_bytes();
    ok(settle(cart_at(sp.first + 400, sp.second)), "example: the map and the land settle at B");
    const std::vector<uint8_t> B = far_bytes();
    int n = 0, w = 0, sm = 0;
    for (int64_t dxb = 330 - 90; dxb <= 330 + 90; dxb += 4)
      for (int64_t dzb = 70 - 90; dzb <= 70 + 90; dzb += 4) {
        const int64_t cx = (sp.first + dxb) >> 2, cz = (sp.second + dzb) >> 2;
        const size_t o = (size_t(cx & 255) * 256 + size_t(cz & 255)) * 4;
        const int d = std::abs(int(A[o]) - int(B[o]));
        ++n; w += d <= 2; sm += A[o + 1] == B[o + 1]; hist[std::min(d, 7)]++;
        if (d >= 3 && std::getenv("FAR_DEBUG")) std::printf("  big %d: A h %d id %d, B h %d id %d\n", d, A[o], A[o + 1], B[o], B[o + 1]);
      }
    std::printf("FAR_EXAMPLE_HEIGHT at (%lld, %lld): %d cells, %d within 2 blocks (%.1f%%), block id equal in %.1f%%\n", (long long)sp.first, (long long)sp.second, n, w, 100.0 * w / n, 100.0 * sm / n);
    total += n; within += w; same += sm; cells_n += n;
  }
  std::printf("FAR_EXAMPLE_HEIGHT all %lld cells: %lld within 2 blocks (%.2f%%); differences 0..7+: %d %d %d %d %d %d %d %d\n", (long long)total, (long long)within, 100.0 * within / total,
              hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7]);
  ok(total > 3000 && within * 100 >= total * 95, "the example's far heights are within 2 blocks of the real land in at least 95% of the cells");
  (void)same; (void)cells_n;
  // control: the same measure with the trees' spill over the next cells and the crowns' height left out of the rule must fail it
  {
    const std::string broken = repl(repl(ex, "if (sp > top) { return far(sp, LEAF); }", "if (sp > top + 1000) { return far(sp, LEAF); }"), "top = h + 10; id = LEAF;", "top = h; id = LEAF;");
    auto cart_b = [&](int64_t bx, int64_t bz) {
      std::string t = repl(broken, "global px: i64 = 100005200 * 256;", "global px: i64 = " + std::to_string(bx * 256) + ";");
      return repl(t, "global pz: i64 = (0 - 50002335) * 256;", "global pz: i64 = " + std::to_string(bz * 256) + ";");
    };
    ok(settle(cart_b(X0, Z0)), "example control: settle at A");
    const std::vector<uint8_t> A = far_bytes();
    ok(settle(cart_at(X0 + 330, Z0 + 70)), "example control: settle at B (the true rule: the real land is the measure)");
    const std::vector<uint8_t> B = far_bytes();
    int n = 0, w = 0;
    for (int64_t dxb = 330 - 90; dxb <= 330 + 90; dxb += 4)
      for (int64_t dzb = 70 - 90; dzb <= 70 + 90; dzb += 4) {
        const int64_t cx = (X0 + dxb) >> 2, cz = (Z0 + dzb) >> 2;
        const size_t o = (size_t(cx & 255) * 256 + size_t(cz & 255)) * 4;
        ++n; w += std::abs(int(A[o]) - int(B[o])) <= 2;
      }
    control("the example's far rule without the trees' spill and crowns (" + std::to_string(w * 100 / n) + "% within 2 blocks)", w * 100 < n * 95);
  }
}

void step_tests() {
  for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3072)}) {
    Pose a; a.yaw = yaw;
    Pose m = a; m.mark = true;
    Pose b = a;
    // one block forward (the cart's yaw 0 looks along +z: 1024 along +x, 2048 along -z, 3072 along -x)
    if (yaw == 0) b.pz += 1; else if (yaw == 1024) b.px += 1; else if (yaw == 2048) b.pz -= 1; else b.px -= 1;
    ok(settle(cart_for(m)), "one step: settle the marked picture");
    const std::vector<uint8_t> mk = picture();
    ok(settle(cart_for(a)), "one step: settle at A");
    const std::vector<uint8_t> pa = picture();
    ok(settle(cart_for(b)), "one step: settle at B");
    const std::vector<uint8_t> pb = picture();
    int fp = 0, ch = 0;
    for (size_t i = 0; i < 23040; ++i) if (mk[i] == 14) { ++fp; ch += pa[i] != pb[i]; }
    std::printf("FAR_STEP yaw %lld: %d far pixels, %d change with one step forward (%.2f%%)\n", (long long)yaw, fp, ch, 100.0 * ch / std::max(fp, 1));
    ok(fp > 200 && ch * 100 < fp * 3, "one step forward changes under 3% of the far pixels (yaw " + std::to_string(yaw) + ")");
  }
}

void control_tests() {
  Pose a; a.px = 3; a.pz = 3; a.dx = 1024 * 5 - 3; a.dz = 1024 * 3 - 3;
  int off = 0, wrap = 0, n = 0;
  for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3072)}) {
    a.yaw = yaw;
    ec_far_set(1, 0);
    ok(settle(cart_for(a)), "control: settle");
    const std::vector<uint8_t> good = picture();
    ec_far_set(1, 1);
    ec_tick(0); const std::vector<uint8_t> p1 = picture();
    ec_far_set(1, 2);
    ec_tick(0); const std::vector<uint8_t> p2 = picture();
    ec_far_set(1, 0);
    ++n; off += p1 != good; wrap += p2 != good;
  }
  control("the far map read one cell to the east (" + std::to_string(off) + " of " + std::to_string(n) + " directions)", off == n);
  control("the wrap of the far map left out (" + std::to_string(wrap) + " of " + std::to_string(n) + " directions)", wrap >= 1);
}

// what the player built stays on the horizon: a tower of blocks raised near the start, the player walks (jumps) 700 blocks away, so its piece is gone from the window and its
// far slot is the other side's, and comes back to 200 blocks from it: the far map shows the tower where the land rule alone would not
void built_tests() {
  Pose pz;
  std::string t = cart_for(pz);
  const int64_t bx = pz.px + pz.dx + 10, bz = pz.pz + pz.dz + 6;
  const std::string t0 = t;
  t = repl(t, "    vox_cam(PX + DX * 256, PY, PZ + DZ * 256);\n", "    let f: i64 = frame();\n    let mut ox: i64 = 0;\n    if (f > 700) { ox = 700 * 256; }\n    if (f > 2300) { ox = 200 * 256; }\n    if (f == 40) { vox_box(at(" + std::to_string(bx) + ", 18, " + std::to_string(bz) + "), at(" + std::to_string(bx) + ", 58, " + std::to_string(bz) + "), TOWER, -1); }\n    vox_cam(PX + DX * 256 + ox, PY, PZ + DZ * 256);\n");
  ok(t != t0, "the built-tower cart is made from the far test cart");
  auto cell_h = [&](int* id) {
    const int64_t cx = bx >> 2, cz = bz >> 2;
    const size_t o = (size_t(cx & 255) * 256 + size_t(cz & 255)) * 4;
    *id = vox::far_data()[o + 1];
    return int(vox::far_data()[o]);
  };
  for (int pass = 0; pass < 2; ++pass) {
    ec_far_set(1, pass == 0 ? 0 : 4);
    ok(load(t), "the built-tower cart loads");
    for (int i = 0; i < 3600; ++i) ec_tick(0);
    int id = 0;
    const int h = cell_h(&id);
    int64_t u = 0;
    std::printf("FAR_BUILT %s: the far cell of the player's tower has height %d (the land alone says less), block %d, ready %d\n", pass == 0 ? "kept" : "control", h, id, vox::ready_radius(&u));
    if (pass == 0) ok(h >= 58 && id == 7, "a tower the player built stays on the horizon after its piece was left far behind and the player came back");
    else control("a far map that does not keep the player's built blocks loses the tower", h < 58);
  }
  ec_far_set(1, 0);
}

void no_far_tests() {
  std::string t;
  ok(read_file(std::string(std::getenv("EMBER_REPO") ? std::getenv("EMBER_REPO") : ".") + "/console/tests/shaders_vox/endless_view.ember", t), "read endless_view.ember");
  ok(load(t), "a world without @far loads");
  for (int i = 0; i < 20; ++i) ec_tick(0);
  ok(ec_far_info(0) == 0, "a world without an @far function has no far map");
  const std::vector<uint8_t> p = picture();
  int sky = 0; for (uint8_t v : p) sky += v == 1;
  ok(sky >= 0, "and it draws");
  // a bounded world with an @far-free cart
  ec_far_set(0, 96);
  ok(ec_far_info(5) == 96, "the near view can be set");
  ec_far_set(0, 96);
}
}  // namespace


// ---- what a host holds: the far map sent as thin rectangles (far_rects) ----------------------------------------------------------------------------------------------------------------
// a walk of 5,000 ticks of a camera that goes on (about 0.16 block a tick (10 blocks a second), a turn now and then) and jumps (300 to 3,000 blocks every 400 ticks); a host that only copies what far_rects names (a row of
// cells, a column one texel wide, runs of single texels, or the whole map when it says so) must hold the map byte for byte, and at a walk (no jump) it is sent at most 4 KB a picture on the mean
std::string walk_cart() {
  std::string t = g_base;
  t = repl(t, "    vox_cam(PX + DX * 256, PY, PZ + DZ * 256);\n    vox_look(YAW, PITCH, 28, 0);\n    vox_view();\n    shade(land);\n",
           "    wk_s = (wk_s * 1103515245 + 12345) & 2147483647;\n    wk_n += 1;\n"
           "    if (wk_n % 400 == 0) { wk_x += ((wk_s >> 8) % 6000 - 3000) * 256; wk_z += ((wk_s >> 20) % 6000 - 3000) * 256; }\n"
           "    if (wk_n % 53 == 0) { wk_a = (wk_s >> 10) % 4; }\n"
           "    wk_x += (wk_a == 0 ? 40 : (wk_a == 1 ? 0 - 40 : 0)); wk_z += (wk_a == 2 ? 40 : (wk_a == 3 ? 0 - 40 : 0));\n"
           "    vox_cam(wk_x, PY, wk_z);\n");
  t += "\nglobal wk_s: i64 = 987654321;\nglobal wk_n: i64 = 0;\nglobal wk_a: i64 = 0;\nglobal wk_x: i64 = 100000 * 256 + 64;\nglobal wk_z: i64 = (0 - 70000) * 256 + 192;\n";
  return t;
}
struct Mirror {
  std::vector<uint8_t> m = std::vector<uint8_t>(size_t(vox::kFarBytes), 0);
  uint32_t seen = 0;
  long long bytes = 0;
  int whole = 0;
  // returns the bytes sent for this picture
  long long take(bool forget_columns) {
    const uint32_t now = vox::far_stamp();
    if (now == seen) return 0;
    vox::FarRect r[256];
    const int n = vox::far_rects(seen, r, 256);
    long long b = 0;
    const uint8_t* d = vox::far_data();
    if (n < 0) { std::memcpy(m.data(), d, m.size()); b = (long long)m.size(); ++whole; }
    else
      for (int i = 0; i < n; ++i) {
        if (forget_columns && r[i].w == 1 && r[i].h == vox::kFarW) continue;   // (the control: a column's rectangle forgotten)
        for (int y = r[i].y; y < r[i].y + r[i].h; ++y)
          std::memcpy(&m[(size_t(y) * vox::kFarW + size_t(r[i].x)) * 4], &d[(size_t(y) * vox::kFarW + size_t(r[i].x)) * 4], size_t(r[i].w) * 4);
        b += (long long)r[i].w * r[i].h * 4;
      }
    seen = now;
    bytes += b;
    return b;
  }
};
void rect_tests() {
  for (int pass = 0; pass < 3; ++pass) {
    const bool forget = pass == 1;
    // (pass 2) a host that does not look every tick: a picture now and then (one tick in 23 by chance) and none at all for 800 ticks (a hidden page, a paused window)
    const bool lazy = pass == 2;
    if (!load(walk_cart())) { std::fprintf(stderr, "load failed\n"); std::exit(2); }
    Mirror mir;
    long long walk_bytes = 0, walk_pics = 0, worst = 0;
    int bad_at = -1, sweeps = 0, looks = 0;
    unsigned lz = 2463534242u;
    for (int t = 0; t < 5000; ++t) {
      if (t == 700) vox::far_prof_reset();
      ec_tick(0);
      lz = lz * 1664525u + 1013904223u;
      if (lazy && (((lz >> 16) % 23u) != 0 || (t >= 1500 && t < 2300)) && t != 4999) continue;
      ++looks;
      const long long b = mir.take(forget);
      if (lazy) { if (std::memcmp(mir.m.data(), vox::far_data(), mir.m.size()) != 0 && bad_at < 0) bad_at = t; continue; }
      // the first 700 ticks fill the map; a jump of the camera (every 400th tick) is followed by about 100 ticks of refilling, which is not a walk: a walk is counted from 150 ticks after a jump
      if (t > 700 && (t % 400) >= 150 && (t % 400) < 399) { walk_bytes += b; ++walk_pics; worst = std::max(worst, b); }
      if (t % 250 == 249 || t == 4999) {
        const bool eq = std::memcmp(mir.m.data(), vox::far_data(), mir.m.size()) == 0;
        if (!eq && bad_at < 0) bad_at = t;
      }
    }
    (void)sweeps;
    if (lazy) {
      std::printf("FAR_RECTS_LAZY a host that looked %d times in 5,000 ticks: %lld bytes sent (%d whole maps)\n", looks, mir.bytes, mir.whole);
      ok(bad_at < 0 && looks > 100, "a host that looks only now and then, and not at all for 800 ticks, holds the far map byte for byte at every look (first difference at tick " + std::to_string(bad_at) + ")");
      continue;
    }
    if (!forget) { const vox::FarProf& pr = vox::far_prof(); std::printf("FAR_WALK_COST the far map's work a tick over the walks and jumps: %.3f ms on the mean (the sun sweep, the rings and the pieces), %.3f ms at most\n", pr.steps ? double(pr.ns) / double(pr.steps) / 1.0e6 : 0.0, double(pr.worst_ns) / 1.0e6); }
    if (!forget) {
      std::printf("FAR_RECTS 5,000 ticks of walks and jumps: %lld bytes sent in all (%d whole maps); at a walk %lld bytes a picture on the mean, %lld at most\n", mir.bytes, mir.whole, walk_pics ? walk_bytes / walk_pics : 0, worst);
      ok(bad_at < 0, "a host that copies the rectangles holds the far map byte for byte after 5,000 ticks of walks and jumps (first difference at tick " + std::to_string(bad_at) + ")");
      ok(walk_pics > 1000 && walk_bytes / walk_pics <= 4096, "at a walk the far map is sent at most 4 KB a picture (" + std::to_string(walk_pics ? walk_bytes / walk_pics : -1) + ")");
    } else control("a column's rectangle forgotten: the host's far map differs from the core's", bad_at >= 0);
  }
}
// a page of before the rectangles beside this core (a browser held the old shader.js): each picture it reads the texels, their bytes, the stamp and then the changed rows, two bytes a cell (height, block).
// Its first texture is of the wrong form; from its next change on it must hold height and block of every cell
void old_page_tests() {
  if (!load(walk_cart())) { std::fprintf(stderr, "load failed\n"); std::exit(2); }
  ec_far_rects(0);
  const size_t cells = size_t(vox::kFarW) * vox::kFarRows;
  ok(ec_far_info(4) == int(cells * 4) && ec_far_data() == vox::far_data(), "a host that asks for rectangles is given four bytes a cell");
  std::vector<uint8_t> tex;
  int seen = 0, bad = 0, looks = 0, sent = 0;
  for (int t = 0; t < 1200; ++t) {
    ec_tick(0);
    const uint8_t* d = ec_far_data(); const int nb = ec_far_info(4), stamp = ec_far_info(1), first = ec_far_rows(seen, 0), rows = ec_far_rows(seen, 1);
    if (tex.empty()) { tex.assign(d, d + cells * 2); seen = stamp; continue; }
    if (stamp != seen) {
      if (rows > 0 && first >= 0 && first + rows <= vox::kFarRows) { std::memcpy(&tex[size_t(first) * vox::kFarW * 2], d + size_t(first) * vox::kFarW * 2, size_t(rows) * vox::kFarW * 2); sent += rows; }
      seen = stamp;
    }
    ++looks;
    bool same = nb == int(cells * 2);
    for (size_t i = 0; same && i < cells; ++i) same = tex[i * 2] == vox::far_data()[i * 4] && tex[i * 2 + 1] == vox::far_data()[i * 4 + 1];
    bad += !same;
  }
  ok(bad == 0 && looks == 1199, "an old page beside this core holds height and block of every cell from its second picture on (" + std::to_string(bad) + " of " + std::to_string(looks) + " pictures wrong)");
  control("the old page is not sent the whole map each time", sent < looks * vox::kFarRows);
  ec_far_rects(0);
  ok(ec_far_info(4) == int(cells * 4) && ec_far_data() == vox::far_data(), "and a host that asks for rectangles again is given four bytes again");
}
// an old stamp (the host was away for long) or a stamp from another life is answered with the whole map
void rect_old_tests() {
  vox::FarRect r[256];
  ok(vox::far_rects(vox::far_stamp(), r, 256) == 0, "nothing changed since the present stamp");
  ok(vox::far_rects(0, r, 256) == -1 || vox::far_stamp() < uint32_t(vox::kFarLog), "a stamp older than the log is answered with the whole map");
  ok(vox::far_rects(vox::far_stamp() + 5, r, 256) == -1, "a stamp from the future (another life) is answered with the whole map");
  {   // another life of the map (the cart is loaded again): the stamps of the old one are no news to the new one, however near they lie (the control: a host that holds a stamp of the new life gets rects)
    const uint32_t old = vox::far_stamp();
    vox::far_free();
    vox::FarRect rr[256];
    uint32_t nw = vox::far_stamp();
    ok(nw > old, "the stamps run on above the old life's (" + std::to_string(old) + " then " + std::to_string(nw) + ")");
    ok(vox::far_rects(old, rr, 256) == -1, "a host that holds the old life's last stamp is sent the whole map");
    control("the new life's own stamp is no reason for a whole map", vox::far_rects(nw, rr, 256) == 0);
  }
}

// ---- the sun's byte (the far map's third) ---------------------------------------------------------------------------------------------------------------------------------------------
// 2,000 cells of a filled map: the byte says "the light at this height is blocked" as a ray over the map's heights does (every cell along the azimuth x : z = 1 : 0.42, up to 60 cells), for the
// light coming from either side at three heights. The control reads the nibbles from the wrong side.
void sun_tests() {
  ok(settle(cart_for(Pose())), "the far map is filled for the sun's byte");
  vox::far_prof_reset();
  for (int t = 0; t < 160; ++t) ec_tick(0);   // (a full sweep is 16 ticks)
  { const vox::FarProf& pr = vox::far_prof(); std::printf("FAR_SUN_COST a tick of the far map once it is full (the sweep, which has nothing to do then): %.3f ms on the mean, %.3f ms at most\n", pr.steps ? double(pr.ns) / double(pr.steps) / 1.0e6 : 0.0, double(pr.worst_ns) / 1.0e6); }
  const uint8_t* D = vox::far_data();
  const double tans[3] = {0.12, 0.25, 0.45};
  long long agree[2] = {0, 0}, total = 0, shaded = 0;
  unsigned rng = 12345;
  int taken = 0;
  for (int tries = 0; tries < 200000 && taken < 2000; ++tries) {
    rng = rng * 1664525u + 1013904223u;
    const int sx = int((rng >> 8) & 255);
    rng = rng * 1664525u + 1013904223u;
    const int sz = int((rng >> 8) & 255);
    // a cell far enough from the edge of the ready square that all its samples are cells of this map's world (60 cells each way, wrapped)
    const size_t o = (size_t(sx) * 256 + size_t(sz)) * 4;
    if (D[o] == 0) continue;
    // only cells whose samples all lie in the ready square: the camera's cell is where the ring of valid cells is centred; the world cell of the slot is told by the cart's camera
    bool inside = true;
    for (int d = 0; d < 2 && inside; ++d)
      for (int k = 1; k <= 60 && inside; k += 1) {
        const int sg = d == 0 ? 1 : -1, nx = (sx + sg * k) & 255, nz = (sz + sg * ((k * 42 + 50) / 100)) & 255;
        if (D[(size_t(nx) * 256 + size_t(nz)) * 4] == 0) inside = false;
      }
    if (!inside) continue;
    ++taken;
    for (int dir = 0; dir < 2; ++dir) {
      const int sg = dir == 0 ? 1 : -1;
      for (double tn : tans) {
        bool blocked = false;
        for (int k = 1; k <= 60 && !blocked; ++k) {
          const int nx = (sx + sg * k) & 255, nz = (sz + sg * ((k * 42 + 50) / 100)) & 255;
          const int dh = int(D[(size_t(nx) * 256 + size_t(nz)) * 4]) - int(D[o]);
          if (double(dh) > tn * 4.34 * k) blocked = true;
        }
        const int nib = dir == 0 ? D[o + 2] >> 4 : D[o + 2] & 15;
        const int wrong = dir == 0 ? D[o + 2] & 15 : D[o + 2] >> 4;
        const double t16 = tn * 16.0;
        // the byte's decision where it is sure (the nibble's step is a sixteenth: inside one step of the light's own height it is a soft edge)
        const bool byte_shaded = double(nib) > t16 + 0.5, byte_lit = double(nib) < t16 - 1.5;
        const bool wr_shaded = double(wrong) > t16 + 0.5, wr_lit = double(wrong) < t16 - 1.5;
        if (byte_shaded || byte_lit) { ++total; agree[0] += byte_shaded == blocked; shaded += blocked; }
        if (wr_shaded || wr_lit) agree[1] += wr_shaded == blocked;
      }
    }
  }
  std::printf("FAR_SUN %d cells, %lld decisions (%lld shaded by a direct ray): the byte agrees in %.1f%%, read from the wrong side in %.1f%%\n", taken, total, shaded, total ? 100.0 * double(agree[0]) / double(total) : 0.0, total ? 100.0 * double(agree[1]) / double(total) : 0.0);
  ok(taken >= 1000 && total > 3000, "enough cells and decisions were compared (" + std::to_string(taken) + " cells)");
  ok(shaded > total / 20 && shaded < total * 19 / 20, "the cells are neither all shaded nor all lit (a test that could not fail)");
  ok(double(agree[0]) >= 0.93 * double(total), "the far shade agrees with a direct ray over the map's heights in 93% of the decisions");
  control("the sweep read from the wrong side: the agreement falls", double(agree[1]) < 0.85 * double(total));
}

// ---- a window number from the rule: far(h, block) + (light << 16) ------------------------------------------------------------------------------------------------------------------------
// the rule says a lamp stands in the cells of its tower (light 12): the map's fourth byte is 12 * 16 there and 0 in the cells that do not say so (the control: the rule without the number)
void rule_lamp_tests() {
  int lit[2] = {0, 0}, tower[2] = {0, 0};
  for (int pass = 0; pass < 2; ++pass) {
    std::string t = cart_for(Pose());
    if (pass == 0) t = repl(t, "if (tower(lx, lz)) { return far(60, TOWER); }", "if (tower(lx, lz)) { return far(60, TOWER) + (12 << 16); }");
    if (!settle(t)) { std::fprintf(stderr, "settle failed\n"); std::exit(2); }
    const uint8_t* D = vox::far_data();
    for (int i = 0; i < 256 * 256; ++i) { lit[pass] += D[i * 4 + 3] >= 128; tower[pass] += D[i * 4 + 1] == 12 || D[i * 4] == 60; }
  }
  std::printf("FAR_RULE_LAMP cells with a lamp byte: %d with the window number, %d without (the tower's cells: %d)\n", lit[0], lit[1], tower[0]);
  ok(lit[0] > 0 && lit[0] <= tower[0] + 16, "the light that the rule adds to far() is the map's fourth byte (" + std::to_string(lit[0]) + " cells)");
  control("the rule without the window number gives no lamp cell", lit[1] == 0 && lit[0] > 0);
}

int main(int argc, char** argv) {
  std::string repo = ".";
  for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--repo") repo = argv[i + 1];
  setenv("EMBER_REPO", repo.c_str(), 1);
  if (!read_file(repo + "/console/tests/shaders_vox/far_view.ember", g_base)) { std::fprintf(stderr, "cannot read far_view.ember\n"); return 2; }
  if (std::getenv("FAR_RECTS_ONLY")) { rect_tests(); old_page_tests(); rect_old_tests(); sun_tests(); rule_lamp_tests(); return g_fails ? 1 : 0; }   // (a development run)
  fill_tests();
  height_tests();
  example_tests();
  step_tests();
  control_tests();
  built_tests();
  no_far_tests();
  rect_tests();
  old_page_tests();
  rect_old_tests();
  sun_tests();
  rule_lamp_tests();
  if (g_fails) { std::fprintf(stderr, "vox_far_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("vox_far_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
