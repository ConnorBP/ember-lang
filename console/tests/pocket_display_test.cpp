// pocket_display_test --repo DIR: the GL-free display core (console/display/display_core.*) against the JS oracle's vectors
// (console/tests/display_lut_vectors.json, made by tools/display/ref.py): the generated GLSL hashes, the six LUTs, the plane
// vector, gauss9 and gapEff pins, the ladder levels, the look helpers and the pass plan's decisions and uniforms.
// Prints "pocket_display_test: PASS".
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "display_core.hpp"
#include "json_lite.hpp"

using namespace ember::display;

static int g_checks = 0, g_fails = 0;
static void ok(bool cond, const std::string& what) {
  ++g_checks;
  if (!cond) {
    ++g_fails;
    if (g_fails <= 40) std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}
static std::string hex(const uint8_t* p, size_t n) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) { s += d[p[i] >> 4]; s += d[p[i] & 15]; }
  return s;
}
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

static void check_glsl() {
  struct G { const char* n; const char* s; unsigned len; uint32_t fnv; };
  const G g[] = {{"HEAD", glsl::kHEAD, glsl::kHEADLen, glsl::kHEADFnv},       {"VS", glsl::kVS, glsl::kVSLen, glsl::kVSFnv},
                 {"FS_EMIT", glsl::kFS_EMIT, glsl::kFS_EMITLen, glsl::kFS_EMITFnv}, {"FS_BLUR", glsl::kFS_BLUR, glsl::kFS_BLURLen, glsl::kFS_BLURFnv},
                 {"FS_COMP", glsl::kFS_COMP, glsl::kFS_COMPLen, glsl::kFS_COMPFnv}};
  for (const G& x : g) {
    const size_t n = std::strlen(x.s);
    ok(n == x.len, std::string("GLSL ") + x.n + " length");
    ok(fnv1a32((const uint8_t*)x.s, n) == x.fnv, std::string("GLSL ") + x.n + " fnv");
    ok(x.len > 20, std::string("GLSL ") + x.n + " is not empty");
  }
  ok(std::strstr(glsl::kFS_COMP, "u_gap") && std::strstr(glsl::kFS_BLUR, "u_off") && std::strstr(glsl::kFS_EMIT, "u_lut"), "GLSL sources are the display.js ones");
  ok(std::strncmp(glsl::kFS_COMP, glsl::kHEAD, glsl::kHEADLen) == 0, "fragment shaders start with the precision HEAD");
}

int main(int argc, char** argv) {
  std::string repo = ".";
  for (int i = 1; i + 1 < argc; ++i)
    if (!std::strcmp(argv[i], "--repo")) repo = argv[i + 1];
  std::ifstream in(repo + "/console/tests/display_lut_vectors.json", std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  jl::Value V;
  if (!in || !jl::parse(ss.str(), V)) { std::fprintf(stderr, "cannot read display_lut_vectors.json under %s\n", repo.c_str()); return 2; }

  check_glsl();

  ok(kPresetCount == 3 && kDefaultPreset == 1 && std::string(kPresets[kDefaultPreset].name) == "soft", "preset table order and default");

  uint8_t pal[64];
  const jl::Value& pv = V.at("palette");
  ok(pv.size() == 16, "palette vector has 16 colours");
  for (int i = 0; i < 16; ++i)
    for (int k = 0; k < 4; ++k) pal[i * 4 + k] = (uint8_t)pv.at(i).at(k).i();

  // the six LUTs
  static uint8_t lut[kLutBytes];
  for (int p = 0; p < kPresetCount; ++p) {
    for (int floor : {0, 55}) {
      const std::string key = std::string(kPresets[p].name) + ":" + std::to_string(floor);
      const jl::Value& want = V.at("luts").at(key);
      ok(want.kind == jl::Value::Obj, key + " vector exists");
      build_lut(pal, kPresets[p], floor, lut);
      ok(fnv1a32(lut, kLutBytes) == (uint32_t)want.at("fnv").n, key + " LUT fnv");
      for (const jl::Value& r : V.at("rows").a) {
        const int row = r.i();
        ok(hex(lut + row * 64, 64) == want.at("rows").at(std::to_string(row)).s, key + " row " + std::to_string(row));
      }
    }
    build_lut(pal, kPresets[p], 0, lut);
    bool same = true;
    for (int i = 0; i < 16; ++i)
      for (int c = 0; c < 3; ++c) if (lut[(100 * 16 + i) * 4 + c] != pal[i * 4 + c]) same = false;
    ok(same, std::string(kPresets[p].name) + ": row 100 at floor 0 equals the palette");
    ok(lut[3] == 255, std::string(kPresets[p].name) + ": VOID accepts bloom fully");
    uint8_t f55[kLutBytes];
    build_lut(pal, kPresets[p], 55, f55);
    ok(f55[(0 * 16 + 7) * 4] == (pal[7 * 4] * 55 + 50) / 100, std::string(kPresets[p].name) + ": floor 55 lifts row 0");
  }

  // the plane vector (soft, floor 0)
  {
    const jl::Value& P = V.at("plane");
    build_lut(pal, kPresets[1], 0, lut);
    const size_t n = P.at("fb").size();
    ok(n > 8 && P.at("plane").size() == n && P.at("rgb").size() == n, "plane vector is well formed");
    int bad = 0;
    for (size_t i = 0; i < n; ++i) {
      const int idx = P.at("fb").at(i).i(), pl = P.at("plane").at(i).i();
      const int lv = pl <= 100 ? pl : P.at("level").i();
      if (hex(lut + (lv * 16 + idx) * 4, 3) != P.at("rgb").at(i).s) ++bad;
    }
    ok(bad == 0, "plane vector: " + std::to_string(bad) + " cells differ");
  }

  // pins (the vectors hold 12 significant digits)
  for (const auto& g : V.at("gapEff").o)
    for (const auto& e : g.second.o) ok(near(gap_eff(std::atof(g.first.c_str()), std::atoi(e.first.c_str())), e.second.n, 5e-12), "gapEff(" + g.first + "," + e.first + ")");
  for (const auto& g : V.at("gauss9").o) {
    double w[5];
    gauss9(std::atof(g.first.c_str()), w);
    for (int k = 0; k < 5; ++k) ok(near(w[k], g.second.at(k).n, 5e-12), "gauss9(" + g.first + ")[" + std::to_string(k) + "]");
    ok(near(w[0] + 2 * (w[1] + w[2] + w[3] + w[4]), 1.0, 1e-12), "gauss9(" + g.first + ") sums to 1");
  }
  ok(gap_eff(0.24, 2) == 0 && gap_eff(0.24, 6) > 0.06, "gapEff is off below 3x");

  // eff_level
  ok(eff_level(0, 0) == 0 && eff_level(100, 0) == 100 && eff_level(50, 0) == 50, "eff_level floor 0");
  ok(eff_level(0, 55) == 55 && eff_level(100, 55) == 100 && eff_level(50, 55) == 78, "eff_level floor 55");
  ok(eff_level(-5, 0) == 0 && eff_level(500, 0) == 100 && eff_level(10, 200) == 100 && eff_level(10, -3) == 10, "eff_level clamps");

  // looks
  {
    int l = 99;
    ok(parse_look("off", l) && l == kLookOff && parse_look("crisp", l) && l == 0 && parse_look("soft", l) && l == 1 && parse_look("glow", l) && l == 2, "parse_look");
    ok(!parse_look("bogus", l) && l == 2 && !parse_look("", l) && !parse_look("Soft", l), "parse_look rejects");
    ok(std::string(look_name(kLookOff)) == "off" && std::string(look_name(1)) == "soft" && std::string(look_label(kLookOff)) == "Off" &&
           std::string(look_label(0)) == "Crisp" && std::string(look_label(1)) == "Soft LCD" && std::string(look_label(2)) == "Warm glow", "look names and labels");
    ok(next_look(kLookOff) == 0 && next_look(0) == 1 && next_look(1) == 2 && next_look(2) == kLookOff, "next_look cycles off crisp soft glow off");
    ok(std::string(preset_for_look(kLookOff).name) == "soft" && std::string(preset_for_look(0).name) == "crisp" && std::string(preset_for_look(7).name) == "soft", "preset_for_look(off) is the default preset");
  }

  // the ladder
  {
    auto lv = [](int p) { std::string s; for (int x : ladder_levels(kPresets[p])) s += (s.empty() ? "" : ",") + std::to_string(x); return s; };
    ok(lv(1) == "0,1,2" && lv(2) == "0,1,2" && lv(0) == "0,2", "ladder_levels: soft/glow 0,1,2, crisp 0,2");
    double a, b;
    ladder_k(kPresets[1], 1, a, b);
    ok(a == 1.3 && b == 0, "ladder_k level 1 drops k2");
    ladder_k(kPresets[1], 2, a, b);
    ok(a == 0 && b == 0, "ladder_k level 2 drops bloom");
    ok(effective_preset(kPresets[2], 1).k1 == 1.4 && effective_preset(kPresets[2], 1).k2 == 0 && effective_preset(kPresets[2], 0).k2 == 0.8, "effective_preset");
  }

  // plan_passes
  {
    DrawState st;
    st.s = 4; st.level = 70;
    const PresetDef& soft = kPresets[1];
    PassPlan p = plan_passes(st, soft, 0, true);
    ok(p.bloom && p.wide && p.n_blur == 4 && p.u_k1 == 1.3 && p.u_k2 == 0.7 && p.u_fx == 1 && p.u_level == 70 && p.u_plane == 0, "soft s4: full bloom");
    ok(p.u_s == 4 && p.u_h == 576 && p.u_gap == gap_eff(0.24, 4) && p.u_vig == 0.25 && p.u_gain == 1, "soft s4: uniforms");
    ok(p.blur[0].off_x == 1.0 / 80 && p.blur[0].off_y == 0 && p.blur[0].dst_w == 80 && p.blur[1].off_y == 1.0 / 72 && p.blur[1].dst_h == 72 &&
           p.blur[2].off_x == 2.0 / 80 && p.blur[2].dst_w == 40 && p.blur[3].off_y == 1.0 / 36 && p.blur[3].dst_h == 36, "blur offsets and targets");
    double w1[5], w2[5];
    gauss9(soft.sig1, w1); gauss9(soft.sig2, w2);
    ok(p.blur[0].w0 == w1[0] && p.blur[1].w[3] == w1[4] && p.blur[2].w0 == w2[0] && p.blur[3].w[0] == w2[1], "blur weights: sigma 1 then sigma 2");
    p = plan_passes(st, kPresets[0], 0, true);
    ok(p.bloom && !p.wide && p.n_blur == 2 && p.u_k1 == 1.0 && p.u_k2 == 0, "crisp never wide");
    DrawState off = st; off.fx = false;
    p = plan_passes(off, soft, 0, true);
    ok(!p.bloom && !p.wide && p.n_blur == 0 && p.u_k1 == 0 && p.u_k2 == 0 && p.u_fx == 0, "fx off: no bloom, u_fx 0");
    p = plan_passes(st, soft, 0, false);
    ok(!p.bloom && !p.wide && p.u_k1 == 0 && p.u_k2 == 0 && p.u_fx == 1, "bloom_ok false: k = 0");
    DrawState s2 = st; s2.s = 2;
    ok(plan_passes(s2, soft, 0, true).u_gap == 0, "s=2 gives gap 0");
    DrawState g = st; g.glow = 0.5;
    p = plan_passes(g, soft, 0, true);
    ok(p.u_k1 == 1.3 * 0.5 && p.u_k2 == 0.7 * 0.5 && p.wide, "glow 0.5 halves k");
    p = plan_passes(st, effective_preset(soft, 1), 0, true);
    ok(p.bloom && !p.wide && p.u_k2 == 0 && p.u_k1 == 1.3, "ladder level 1: no wide pass");
    p = plan_passes(st, effective_preset(soft, 2), 0, true);
    ok(!p.bloom && p.u_k1 == 0 && p.u_gap > 0, "ladder level 2: no bloom, the grid stays");
    DrawState c = st; c.level = 250; c.plane = true; c.gain = 1.5;
    p = plan_passes(c, soft, 0, true);
    ok(p.u_level == 100 && p.u_plane == 1 && p.u_gain == 1.5, "level clamps, plane and gain pass through");
    c.level = -4;
    ok(plan_passes(c, soft, 0, true).u_level == 0, "level clamps below");
    for (int s = 1; s <= 8; ++s) { DrawState d = st; d.s = s; ok(plan_passes(d, soft, 0, true).u_h == 144.0 * s, "u_h = 144s"); }
  }

  if (g_fails) { std::fprintf(stderr, "pocket_display_test: %d of %d checks FAILED\n", g_fails, g_checks); return 1; }
  std::printf("pocket_display_test: PASS (%d checks)\n", g_checks);
  return 0;
}
