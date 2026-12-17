// pocket_display_test --repo DIR: the GL-free display core (console/display/display_core.*) against the JS oracle's vectors
// (console/tests/display_lut_vectors.json, made by tools/display/ref.py): the generated GLSL hashes, the six LUTs, the plane
// vector, gauss9 and gapEff pins, the ladder levels, the look helpers and the pass plan's decisions and uniforms. Then the
// ladder and the screen model (Calm slew/limiter, redraw-on-change, the ladder glue) replayed against
// console/tests/display_native_vectors.json, which tools/display/gen_native_display.cjs records from web/console/render.js:
// decisions, integers and call sequences must match exactly, doubles within 1e-9 relative.
// Prints "pocket_display_test: PASS".
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <map>
#include <vector>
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

// ---- display_native_vectors.json: the ladder and the screen model against the recorded render.js ---------------------------------
static bool rel(double a, double b) { return a == b || std::fabs(a - b) <= 1e-9 * std::fabs(b); }
static std::vector<int> ints(const jl::Value& v) { std::vector<int> o; for (const jl::Value& x : v.a) o.push_back(x.i()); return o; }
static LadderKey key_of(const jl::Value& k) {
  LadderKey o;
  o.look = k.at("look").s; o.levels = ints(k.at("levels")); o.s = k.at("s").n; o.w = k.at("w").n; o.h = k.at("h").n; o.gen = k.at("gen").n;
  return o;
}
static void check_status(const LadderStatus& a, const jl::Value& b, const std::string& ctx) {
  auto I = [&](const char* k, int v) { ok(v == b.at(k).i(), ctx + " status." + k + " " + std::to_string(v) + " != " + std::to_string(b.at(k).i())); };
  auto D = [&](const char* k, double v) { ok(rel(v, b.at(k).n), ctx + " status." + k + " " + std::to_string(v) + " != " + std::to_string(b.at(k).n)); };
  I("level", a.level); I("n", a.n); I("from", a.from); I("m", a.m); I("wait", a.wait); I("backoff", a.backoff); I("probe", a.probe);
  I("probeWait", a.probeWait); I("tried", a.tried); I("kept", a.kept); I("reverted", a.reverted); I("refined", a.refined);
  I("probes", a.probes); I("raised", a.raised); I("counted", a.counted); I("warm", a.warm); I("failedRun", a.failedRun);
  D("F", a.F); D("T", a.T); D("mean", a.mean); D("base", a.base); D("trialMean", a.trialMean); D("checkMean", a.checkMean);
  D("refineMean", a.refineMean); D("probeBase", a.probeBase); D("probeMean", a.probeMean);
  ok(a.state == b.at("state").s, ctx + " status.state " + a.state + " != " + b.at("state").s);
  ok(a.levels == ints(b.at("levels")), ctx + " status.levels");
  ok(a.resting == b.at("resting").b, ctx + " status.resting");
  ok(a.forgave == b.at("forgave").s, ctx + " status.forgave");
}
static void check_ladder_vectors(const jl::Value& V) {
  const jl::Value& sessions = V.at("ladder");
  ok(sessions.size() >= 30, "ladder vectors: many sessions");
  size_t frames = 0, moves = 0;
  for (const jl::Value& s : sessions.a) {
    const std::string name = "ladder:" + s.at("name").s;
    Ladder L(ints(s.at("levels")));
    std::vector<std::array<int, 3>> ch;
    for (const jl::Value& op : s.at("ops").a) {
      const std::string& k = op.at("k").s;
      if (k == "f") {
        for (const jl::Value& r : op.at("rle").a)
          for (int n = r.at(2).i(); n > 0; --n) {
            const int was = L.level();
            const bool moved = L.frame(r.at(0).n, r.at(1).i() != 0);
            ++frames;
            if (moved != (L.level() != was)) ok(false, name + ": frame() result disagrees with the level");
            if (L.level() != was) { ch.push_back({L.status().counted, was, L.level()}); ++moves; }
          }
      } else if (k == "sync") {
        ok(L.sync(key_of(op.at("key"))) == op.at("ret").b, name + ": sync() result");
      } else if (k == "forgive") {
        L.forgive(op.at("why").s.c_str());
      } else if (k == "reset") {
        L.reset();
      } else {
        ok(false, name + ": unknown op " + k);
      }
    }
    const jl::Value& want = s.at("changes");
    bool same = want.size() == ch.size();
    for (size_t i = 0; same && i < ch.size(); ++i) same = want.at(i).at(0).i() == ch[i][0] && want.at(i).at(1).i() == ch[i][1] && want.at(i).at(2).i() == ch[i][2];
    ok(same, name + ": level changes (" + std::to_string(ch.size()) + " vs " + std::to_string(want.size()) + ")");
    check_status(L.status(), s.at("final"), name);
  }
  ok(frames > 100000 && moves > 50, "ladder vectors exercise many frames and level changes");
}

struct Call {
  std::string kind, label;
  uint32_t pal_fnv = 0, lut_fnv = 0, fb_fnv = 0, plane_fnv = 0;
  bool has_plane = false;
  double k1 = 0, k2 = 0;
  int floor = 0;
  DrawState st;
};
struct RecSink : Sink {
  std::vector<Call> calls;
  uint8_t pal[64] = {};
  void set_palette(const uint8_t p[64]) override {
    std::memcpy(pal, p, 64);
    Call c; c.kind = "pal"; c.pal_fnv = fnv1a32(p, 64); calls.push_back(c);
  }
  void set_look(const PresetDef& P, int floor) override {
    static uint8_t lut[kLutBytes];
    build_lut(pal, P, floor, lut);
    Call c; c.kind = "look"; c.label = P.label; c.k1 = P.k1; c.k2 = P.k2; c.floor = floor; c.lut_fnv = fnv1a32(lut, kLutBytes); calls.push_back(c);
  }
  void draw(const DrawState& st, const uint8_t* fb, const uint8_t* plane) override {
    Call c; c.kind = "draw"; c.st = st; c.fb_fnv = fnv1a32(fb, 160 * 144);
    if (plane) { c.has_plane = true; c.plane_fnv = fnv1a32(plane, 160 * 144); }
    if ((plane != nullptr) != st.plane) ok(false, "draw: plane pointer and DrawState.plane disagree");
    calls.push_back(c);
  }
};
static void check_calls(const std::vector<Call>& got, const jl::Value& want, const std::string& ctx) {
  if (got.size() != want.size()) { ok(false, ctx + ": " + std::to_string(got.size()) + " pipe calls, want " + std::to_string(want.size())); return; }
  for (size_t i = 0; i < got.size(); ++i) {
    const Call& c = got[i];
    const jl::Value& w = want.at(i);
    const std::string cx = ctx + " call " + std::to_string(i) + " (" + w.at(0).s + ")";
    if (c.kind != w.at(0).s) { ok(false, cx + ": kind " + c.kind); continue; }
    if (c.kind == "pal") ok(c.pal_fnv == (uint32_t)w.at(1).n, cx + " palette fnv");
    else if (c.kind == "look")
      ok(c.label == w.at(1).s && rel(c.k1, w.at(2).n) && rel(c.k2, w.at(3).n) && c.floor == w.at(4).i() && c.lut_fnv == (uint32_t)w.at(5).n, cx + " look " + c.label);
    else
      ok(c.st.level == w.at(1).i() && (w.at(2).kind == jl::Value::Null ? !c.has_plane : (c.has_plane && c.plane_fnv == (uint32_t)w.at(2).n)) &&
             c.st.s == w.at(3).i() && c.st.fx == w.at(4).b && c.st.glow == w.at(5).n && rel(c.st.gain, w.at(6).n) && c.fb_fnv == (uint32_t)w.at(7).n,
         cx + " draw level " + std::to_string(c.st.level) + " gain " + std::to_string(c.st.gain) + " want " + std::to_string(w.at(6).n));
  }
}
static std::vector<uint8_t> unhex(const std::string& h) {
  std::vector<uint8_t> o;
  for (size_t i = 0; i + 1 < h.size(); i += 2) o.push_back((uint8_t)std::strtol(h.substr(i, 2).c_str(), nullptr, 16));
  return o;
}
static void check_screen_vectors(const jl::Value& V) {
  std::map<std::string, std::vector<uint8_t>> bufs, pals;
  for (const auto& b : V.at("buffers").o) {
    std::vector<uint8_t>& o = bufs[b.first];
    for (const jl::Value& r : b.second.a) o.insert(o.end(), (size_t)r.at(1).i(), (uint8_t)r.at(0).i());
    ok(o.size() == 160 * 144, "buffer " + b.first + " is 160x144");
  }
  for (const auto& p : V.at("palettes").o) pals[p.first] = unhex(p.second.s);
  const jl::Value& sessions = V.at("screen");
  ok(sessions.size() >= 10, "screen vectors: sessions");
  size_t presented = 0, refused = 0;
  for (const jl::Value& s : sessions.a) {
    const std::string name = "screen:" + s.at("name").s;
    RecSink sink;
    ScreenModel m(sink);
    check_calls(sink.calls, s.at("init"), name + " init");
    int opn = 0;
    for (const jl::Value& op : s.at("ops").a) {
      const std::string k = op.at("op").s, cx = name + " op " + std::to_string(opn++) + " " + k;
      sink.calls.clear();
      bool have_ret = false, ret = false;
      if (k == "palette") m.set_palette(pals.at(op.at("pal").s).data());
      else if (k == "screen") { int l = 99; if (!parse_look(op.at("name").s, l)) l = 99; m.set_screen(l); }
      else if (k == "floor") m.set_floor(op.at("n").i());
      else if (k == "calm") m.set_calm(op.at("on").b);
      else if (k == "level") m.set_level(op.at("n").i());
      else if (k == "invalidate") m.invalidate();
      else if (k == "resize") m.resize(op.at("s").i(), op.at("w").n, op.at("h").n);
      else if (k == "draw") {
        const uint8_t* plane = op.at("plane").kind == jl::Value::Null ? nullptr : bufs.at(op.at("plane").s).data();
        ret = m.draw(bufs.at(op.at("fb").s).data(), op.at("level").i(), plane);
        have_ret = true;
        (ret ? presented : refused)++;
      } else if (k == "frame") m.frame(op.at("now").n, op.at("drew").b);
      else if (k == "forgive") m.forgive(op.at("why").s.c_str());
      else { ok(false, cx + ": unknown op"); continue; }
      if (have_ret) ok(ret == op.at("ret").b, cx + ": draw() returned " + (ret ? "true" : "false"));
      check_calls(sink.calls, op.at("calls"), cx);
      const jl::Value& a = op.at("after");
      ok(m.shown() == a.at(0).i() && rel(m.gain(), a.at(1).n) && m.ladder_level() == a.at(2).i() && (int)m.plane() == a.at(3).i() && std::string(look_name(m.look())) == a.at(4).s,
         cx + ": getters shown " + std::to_string(m.shown()) + " gain " + std::to_string(m.gain()) + " ladder " + std::to_string(m.ladder_level()));
    }
    check_status(m.ladder_status(), s.at("final"), name + " final");
  }
  ok(presented > 500 && refused > 20, "screen vectors present and refuse draws (" + std::to_string(presented) + "/" + std::to_string(refused) + ")");
}

// Unit cases that need no recording: forgive / reset, stalls and NaN, the context restore, cpu_lut.
struct NullSink : Sink {
  int pal = 0, look = 0, draws = 0;
  void set_palette(const uint8_t*) override { ++pal; }
  void set_look(const PresetDef&, int) override { ++look; }
  void draw(const DrawState&, const uint8_t*, const uint8_t*) override { ++draws; }
};
static void check_units() {
  const LadderKey key{"soft", {0, 1, 2}, 3, 480, 432, 0};
  // a slow window is offered whenever a trial could start and every trial fails (17.5 ms at every level): three failures rest it
  auto offer = [](Ladder& L) { const LadderStatus t = L.status(); return t.state == "watch" && t.wait == 0 && t.level == 0 ? 25.0 : 17.5; };
  Ladder L({0, 1, 2});
  ok(L.sync(key) && !L.sync(key), "sync: the first call resets, an unchanged key does not");
  for (int i = 0; i < 60000 && L.status().reverted < 3; ++i) L.frame(offer(L), true);
  LadderStatus a = L.status();
  ok(a.failedRun == 3 && a.resting && a.F > 0 && a.wait > 0 && a.tried == 3, "three failed trials rest the ladder");
  L.forgive("cart");
  LadderStatus b = L.status();
  ok(b.failedRun == 0 && !b.resting && b.forgave == "cart" && b.F == a.F && b.wait == a.wait && b.backoff == a.backoff && b.level == a.level &&
         b.state == a.state && b.tried == a.tried && b.reverted == a.reverted && b.counted == a.counted && b.n == a.n && b.warm == a.warm,
     "forgive zeroes failedRun and nothing else");
  Ladder L2;
  L2.forgive("visible");
  ok(L2.status().forgave == "visible" && L2.status().failedRun == 0, "forgive on a fresh ladder records the reason");
  L2.forgive(nullptr);
  ok(L2.status().forgave.empty(), "forgive(null) is an empty reason");
  L.reset();
  b = L.status();
  ok(b.failedRun == 0 && b.F == 0 && b.wait == 0 && b.backoff == 600 && b.counted == 0 && b.warm == 60 && b.state == "watch" && b.level == 0 && b.forgave == "cart" &&
         b.levels == std::vector<int>({0, 1, 2}),
     "reset restarts everything but keeps the levels and the last forgive reason");
  Ladder one({0});
  ok(one.status().state == "off" && !one.frame(50, true) && one.status().counted == 1, "a one-level ladder is off but counts");
  Ladder st({0, 1, 2});
  const double nan = std::nan("");
  ok(!st.frame(nan, true) && !st.frame(0, true) && !st.frame(-3, true) && !st.frame(251, true) && !st.frame(16.7, false) && st.status().counted == 0,
     "zero, negative, NaN, over-STALL and unpresented intervals are not counted");
  ok(!st.frame(250, true) && st.status().counted == 1, "an interval of exactly STALL_MS is counted");

  // the model: a context restore resets the ladder and hands the sink the palette and look again
  NullSink ns;
  ScreenModel m(ns);
  ok(ns.pal == 1 && ns.look == 1 && ns.draws == 0, "ScreenModel construction sets the palette and the look once");
  ok(m.look() == kDefaultPreset && m.shown() == 100 && m.gain() == 1 && m.ladder_level() == 0, "ScreenModel starts at the default preset");
  m.context_restored();
  ok(ns.pal == 2 && ns.look == 2 && ns.draws == 0, "context_restored re-sends the palette and look");
  m.set_screen(kLookOff);
  m.set_screen(77);
  ok(m.look() == kDefaultPreset, "set_screen(garbage) is the default preset");
  m.set_screen(kLookOff);
  ok(std::string(look_name(m.look())) == "off", "set_screen(off)");
  {  // with the look off the LUT preset is the default one, the ladder has one level and frame() feeds nothing
    for (int i = 0; i < 100; ++i) m.frame(40.0 * (i + 1), true);
    ok(m.ladder_status().counted == 0 && m.ladder_status().levels == std::vector<int>({0}), "look off: levels [0], frame() does not feed the ladder");
    static uint8_t fb[160 * 144];
    ok(m.draw(fb, 100, nullptr) && !m.draw(fb, 100, nullptr), "redraw-on-change: the first draw presents, an identical one does not");
    ok(m.draw(fb, 60, nullptr) && !m.draw(fb, 60, nullptr), "a backlight change presents");
  }
  // cpu_lut: gain 1 is the LUT row untouched; gain < 1 is floor(c * sqrt(gain) + 0.5) per channel, alpha 255
  {
    uint8_t pal[64];
    for (int i = 0; i < 64; ++i) pal[i] = (uint8_t)((i * 37 + 11) & 255);
    for (int i = 0; i < 16; ++i) pal[i * 4 + 3] = 255;
    NullSink ns2;
    ScreenModel m2(ns2);
    m2.set_palette(pal);
    uint8_t row[64], g[64];
    m2.cpu_lut(100, 1.0, row);
    bool same = true;
    for (int i = 0; i < 16; ++i) for (int c = 0; c < 3; ++c) same = same && row[i * 4 + c] == pal[i * 4 + c];
    ok(same, "cpu_lut at gain 1 is the palette at level 100 (floor 0)");
    m2.cpu_lut(100, 0.25, g);
    bool half = true;
    for (int i = 0; i < 16; ++i) { for (int c = 0; c < 3; ++c) half = half && g[i * 4 + c] == (uint8_t)std::floor(pal[i * 4 + c] * 0.5 + 0.5); half = half && g[i * 4 + 3] == 255; }
    ok(half, "cpu_lut at gain 0.25 scales every channel by sqrt(gain), rounded");
    m2.cpu_lut(40, 1.0, row);
    ok(row[0] == m2.lut()[40 * 64], "cpu_lut reads the LUT row of the level");
  }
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

  {
    std::ifstream nin(repo + "/console/tests/display_native_vectors.json", std::ios::binary);
    std::stringstream ns;
    ns << nin.rdbuf();
    jl::Value N;
    if (!nin || !jl::parse(ns.str(), N)) { std::fprintf(stderr, "cannot read display_native_vectors.json under %s\n", repo.c_str()); return 2; }
    check_ladder_vectors(N);
    check_screen_vectors(N);
    check_units();
  }

  if (g_fails) { std::fprintf(stderr, "pocket_display_test: %d of %d checks FAILED\n", g_fails, g_checks); return 1; }
  std::printf("pocket_display_test: PASS (%d checks)\n", g_checks);
  return 0;
}
