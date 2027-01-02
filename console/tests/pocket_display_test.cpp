// pocket_display_test --repo DIR: the GL-free display core (console/display/display_core.*) against the JS oracle's vectors
// (console/tests/display_lut_vectors.json, made by tools/display/ref.py): the generated GLSL hashes, the six LUTs, the plane
// vector, gauss9 and gapEff pins, the ladder levels, the look helpers and the pass plan's decisions and uniforms. Then the
// ladder and the screen model (Calm slew/limiter, redraw-on-change, the ladder glue) replayed against
// console/tests/display_native_vectors.json, which tools/display/gen_native_display.cjs records from web/console/render.js:
// decisions, integers and call sequences must match exactly, doubles within 1e-9 relative.
// Then DisplayGl (the GLES2 pipeline, console/display/display_gl.*) on a recording GL table, no GL context needed: its draw calls
// against the "passes" vectors recorded from tools/display/display.js on a mock WebGL (order, targets, viewports, programs, the
// texture on every sampler, every float uniform bit-exact but the gauss weights, which may differ by one float ulp), a strict-GLES2
// lint of every call, and the present geometry of the handheld and full layouts.
// Prints "pocket_display_test: PASS".
#include <cctype>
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
#include "display_gl.hpp"
#include "display_gl_recorder.hpp"
#include "json_lite.hpp"
#include "shell_layout.hpp"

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

// Where the halo goes to one compute dispatch without being asked: the one chip and driver it was measured on, and nowhere else.
static void check_halo_compute_wanted() {
  const char* g31 = "Mali-G31";
  const char* r13 = "OpenGL ES 3.2 v1.r13p0-01rel0.0123456789abcdef0123456789abcdef";
  ok(halo_compute_wanted(nullptr, g31, r13) && halo_compute_wanted("", g31, r13), "the dispatch is the default on the measured chip and driver");
  for (const char* v : {"OpenGL ES 3.2 v1.r12p0-01rel0.0123", "OpenGL ES 3.2 v1.r20p0-01rel0.0123", "OpenGL ES 3.2 v1.g2p0-01eac0.0123", "OpenGL ES 3.1 Mesa 22.3.6", ""})
    ok(!halo_compute_wanted(nullptr, g31, v), std::string("another driver of the same chip keeps the passes: ") + v);
  for (const char* r : {"Mali-G52", "Mali-400 MP", "Mali-T860", "Mali-G610", "llvmpipe (LLVM 15.0.6, 256 bits)", "AMD Radeon Graphics", "Adreno (TM) 630", ""})
    ok(!halo_compute_wanted(nullptr, r, r13), std::string("another chip keeps the passes: ") + r);
  ok(!halo_compute_wanted(nullptr, "Mali-G31 (Panfrost)", "OpenGL ES 3.1 Mesa 23.0.0"), "the free driver for the same chip keeps the passes");
  ok(halo_compute_wanted("compute", "llvmpipe", "OpenGL ES 3.2 Mesa 22.3.6") && halo_compute_wanted("compute", "", ""), "EMBER_HALO=compute asks for it anywhere");
  ok(!halo_compute_wanted("gpu", g31, r13) && !halo_compute_wanted("cpu", g31, r13) && !halo_compute_wanted("passes", g31, r13), "any other word keeps the passes on the measured chip too");
}

static void check_glsl() {
  struct G { const char* n; const char* s; unsigned len; uint32_t fnv; };
#define EMBER_G(n) {#n, glsl::k##n, glsl::k##n##Len, glsl::k##n##Fnv}
  const G g[] = {EMBER_G(HEAD), EMBER_G(VS), EMBER_G(FS_FIRST), EMBER_G(FS_ACROSS), EMBER_G(FS_DOWN), EMBER_G(VS_WIN), EMBER_G(FS_WIN), EMBER_G(FS_FLAT)};
#undef EMBER_G
  for (const G& x : g) {
    const size_t n = std::strlen(x.s);
    ok(n == x.len, std::string("GLSL ") + x.n + " length");
    ok(fnv1a32((const uint8_t*)x.s, n) == x.fnv, std::string("GLSL ") + x.n + " fnv");
    ok(x.len > 20, std::string("GLSL ") + x.n + " is not empty");
  }
  ok(std::strstr(glsl::kFS_WIN, "u_gap") && std::strstr(glsl::kFS_ACROSS, "u_tab") && std::strstr(glsl::kFS_FIRST, "u_lut"), "GLSL sources are the display.js ones");
  for (const char* f : {glsl::kFS_FIRST, glsl::kFS_ACROSS, glsl::kFS_DOWN})
    ok(std::strncmp(f, glsl::kHEAD, glsl::kHEADLen) == 0, "the small passes' shaders start with the precision HEAD");
  // the window's shaders run on 16-bit floats, but the texture coordinate must not: 160 cells x the scale do not fit 10 bits
  for (const char* f : {glsl::kFS_WIN, glsl::kFS_FLAT})
    ok(std::strncmp(f, "#ifdef GL_FRAGMENT_PRECISION_HIGH\nvarying highp vec2 v_uv;", 58) == 0 && std::strstr(f, "precision mediump float;"), "the window's texture coordinate is highp");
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
  uint8_t glow[32];
  RecSink() { std::memcpy(glow, kDefaultGlow, 32); }
  void set_palette(const uint8_t p[64], const uint8_t g[32], bool) override {
    std::memcpy(pal, p, 64);
    std::memcpy(glow, g ? g : kDefaultGlow, 32);
    Call c; c.kind = "pal"; c.pal_fnv = fnv1a32(p, 64); calls.push_back(c);
  }
  void set_look(const PresetDef& P, int floor, const uint8_t* model_lut) override {
    static uint8_t lut[kLutBytes];
    build_lut(pal, P, floor, lut, glow);
    if (model_lut) ok(std::memcmp(lut, model_lut, kLutBytes) == 0, "the table the model hands the sink equals the sink's own build");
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
      else if (k == "sync") {
        const std::vector<uint8_t> p = unhex(op.at("hex").s), g = unhex(op.at("glow").s);
        ok(p.size() == 64 && g.size() == 32, cx + ": sync bytes");
        ret = m.sync_palette(p.data(), g.data(), op.at("snap").b);
        have_ret = true;
      }
      else if (k == "screen") { int l = 99; if (!parse_look(op.at("name").s, l)) l = 99; m.set_screen(l); }
      else if (k == "floor") m.set_floor(op.at("n").i());
      else if (k == "calm") m.set_calm(op.at("on").b);
      else if (k == "level") m.set_level(op.at("n").i());
      else if (k == "clock") m.clock(op.at("n").i());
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
      if (have_ret) ok(ret == op.at("ret").b, cx + ": " + k + "() returned " + (ret ? "true" : "false"));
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
  void set_palette(const uint8_t*, const uint8_t*, bool) override { ++pal; }
  void set_look(const PresetDef&, int, const uint8_t*) override { ++look; }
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

  // hold(level): deterministic ladder level for tests without waiting for warmup/trials
  {
    Ladder H({0, 1, 2});
    H.hold(1);
    ok(H.held_level() == 1 && H.level() == 1 && H.status().state == "off", "Ladder::hold(1) holds level 1 with state off");
    bool moved = false;
    for (int i = 0; i < 200; ++i) moved |= H.frame(40.0, true);
    ok(!moved && H.level() == 1, "held ladder ignores slow frames");
    H.sync({"crisp", {0, 2}, 3, 480, 432, 0});
    ok(H.level() == 0, "hold(1) on crisp {0,2} clamps down to 0");
    H.hold(2);
    ok(H.level() == 2, "hold(2) on crisp {0,2} holds 2");
    H.sync(key);
    ok(H.level() == 2, "sync preserves held level 2");
    H.hold(-1);
    ok(H.held_level() == -1 && H.level() == 0 && H.status().state == "watch", "hold(-1) restores automatic watch at level 0");

    NullSink hs;
    ScreenModel hm(hs);
    hm.set_screen(1);  // soft: levels {0, 1, 2}
    const int look_before = hs.look;
    hm.hold_ladder_level(1);
    ok(hm.ladder_level() == 1 && hm.effective_look().k1 > 0 && hm.effective_look().k2 == 0 && hs.look > look_before,
       "ScreenModel::hold_ladder_level(1) drops k2 and updates sink look");
    hm.hold_ladder_level(2);
    ok(hm.ladder_level() == 2 && hm.effective_look().k1 == 0 && hm.effective_look().k2 == 0,
       "ScreenModel::hold_ladder_level(2) drops bloom");
    hm.context_restored();
    ok(hm.ladder_level() == 2, "context_restored keeps held ladder level");
    hm.set_screen(0);  // crisp: {0, 2}
    ok(hm.ladder_level() == 2, "set_screen(crisp) keeps held level 2");
    hm.set_screen(kLookOff);
    ok(hm.ladder_level() == 0, "set_screen(off) clamps held level to 0");
    hm.set_screen(1);
    ok(hm.ladder_level() == 2, "set_screen(soft) restores held level 2");
    hm.hold_ladder_level(-1);
    ok(hm.ladder_level() == 0 && hm.ladder_status().state == "watch", "hold_ladder_level(-1) releases hold");
  }

  // the model: a context restore resets the ladder and hands the sink the palette and look again
  NullSink ns;
  ScreenModel m(ns);
  ok(ns.pal == 1 && ns.look == 1 && ns.draws == 0, "ScreenModel construction sets the palette and the look once");
  ok(m.look() == kDefaultPreset && m.shown() == 100 && m.gain() == 1 && m.ladder_level() == 0, "ScreenModel starts at the default preset");

  // F4: Calm's flash limiter with a table of brightness values gives the very same gain as the per-pixel sum (a light plane, random pictures)
  {
    NullSink s;
    ScreenModel cm(s);
    uint8_t cpal[64];
    for (int i = 0; i < 16; ++i) { cpal[i * 4] = uint8_t(i * 16); cpal[i * 4 + 1] = uint8_t(i * 15); cpal[i * 4 + 2] = uint8_t(i * 12); cpal[i * 4 + 3] = 255; }
    cm.set_palette(cpal);
    cm.set_calm(true);
    uint32_t r = 12345;
    auto rnd = [&]() { r = r * 1664525u + 1013904223u; return r >> 8; };
    auto mean_y = [&](const uint8_t* fb, const uint8_t* plane, int shown) {   // the old loop, written out
      double y = 0;
      const uint8_t* lb = cm.lut();
      for (int i = 0; i < 160 * 144; ++i) {
        const int l = plane[i] > 100 ? shown : plane[i];
        const int o = (l * 16 + (fb[i] & 15)) * 4;
        const double rr = lb[o] / 255.0, g = lb[o + 1] / 255.0, b = lb[o + 2] / 255.0;
        y += 0.2126 * rr * rr + 0.7152 * g * g + 0.0722 * b * b;
      }
      return y / (160 * 144);
    };
    std::vector<uint8_t> fb(160 * 144), plane(160 * 144);
    double prev = 0;
    bool primed = false;
    int same = 0, frames = 0, dimmed = 0;
    for (int f = 0; f < 40; ++f) {
      for (int i = 0; i < 160 * 144; ++i) {
        fb[i] = uint8_t(f % 4 == 3 ? 15 - (rnd() & 1) : f % 4 == 2 ? (rnd() & 1) : (rnd() & 15));
        plane[i] = uint8_t((rnd() % 5 == 0) ? 255 : rnd() % 101);
      }
      cm.clock(60);                                      // this test is about the brightness limiter: a window of cart frames between pictures keeps the colour guard out of it
      cm.draw(fb.data(), 100, plane.data());
      const double y = mean_y(fb.data(), plane.data(), cm.shown());
      const double cap = prev + ScreenModel::kRise;
      const double gain = primed && y > cap && y > 0 ? cap / y : 1;
      prev = y * gain;
      primed = true;
      ++frames;
      if (cm.gain() == gain) ++same;
      if (gain < 1) ++dimmed;
    }
    ok(same == frames, "F4: the limiter's gain equals the per-pixel sum's, bit for bit, in " + std::to_string(frames) + " random pictures (" + std::to_string(same) + " do)");
    ok(dimmed >= 3, "F4: the test saw the limiter act (" + std::to_string(dimmed) + " pictures dimmed)");
  }

  // F1b: idle_ok() says "a loop turn without a tick may skip draw()" only when nothing is waiting to be drawn
  {
    NullSink s;
    ScreenModel im(s);
    std::vector<uint8_t> fb(160 * 144, 3);
    ok(!im.idle_ok(), "idle_ok: not before the first picture");
    im.draw(fb.data(), 100, nullptr);
    ok(im.idle_ok(), "idle_ok: after a picture");
    const int draws = s.draws;
    uint8_t pal[64] = {};
    ok(!im.sync_palette(pal, nullptr, false) || !im.idle_ok(), "idle_ok: a new palette marks the model");
    im.draw(fb.data(), 100, nullptr);
    ok(im.idle_ok() && s.draws > draws, "idle_ok: drawn again after the palette change");
    im.set_level(50);
    ok(!im.idle_ok(), "idle_ok: not after a new level");
    im.draw(fb.data(), 50, nullptr);
    ok(im.idle_ok(), "idle_ok: after that picture");
    im.mark_dirty();
    ok(!im.idle_ok(), "idle_ok: not after mark_dirty");
    im.draw(fb.data(), 50, nullptr);
    im.set_screen(kLookOff);
    im.draw(fb.data(), 50, nullptr);
    ok(im.idle_ok(), "idle_ok: after a look change was drawn");
    im.resize(4, 640, 576);
    im.draw(fb.data(), 50, nullptr);
    ok(im.idle_ok(), "idle_ok: after a resize was drawn");
    fb[100] = 4;                                       // a tick changed one byte
    ok(im.draw(fb.data(), 50, nullptr), "the changed byte is drawn");
    im.set_calm(true);
    im.draw(fb.data(), 50, nullptr);
    ok(!im.idle_ok(), "idle_ok: never with Calm on");
  }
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

// "Did the picture change?" (F1a): ScreenModel::draw compares with memcmp; it must present in exactly the turns the old byte loop did and keep the same
// stored picture. A reference model runs the old loop beside it over random frames, one changed byte at the first and last place, and the light plane
// switched on, off and on again.
struct KeepSink : Sink {
  int draws = 0;
  std::vector<uint8_t> fb, plane;
  bool had_plane = false;
  void set_palette(const uint8_t*, const uint8_t*, bool) override {}
  void set_look(const PresetDef&, int, const uint8_t*) override {}
  void draw(const DrawState&, const uint8_t* f, const uint8_t* p) override {
    ++draws;
    fb.assign(f, f + 160 * 144);
    had_plane = p != nullptr;
    if (p) plane.assign(p, p + 160 * 144); else plane.clear();
  }
};
static void check_change_detect() {
  const int N = 160 * 144;
  KeepSink ks;
  ScreenModel m(ks);
  m.set_screen(kLookOff);
  std::vector<uint8_t> rfb(N, 0), rpl(N, 0);           // the old loop's stored picture
  bool rplane = false, rhave = false;
  uint32_t seed = 12345;
  auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
  std::vector<uint8_t> fb(N), pl(N);
  int bad = 0, turns = 0, drawn = 0;
  for (int t = 0; t < 400; ++t) {
    // what the frame is, as a function of the turn
    const int kind = t % 8;
    if (kind == 0 || kind == 5) for (int i = 0; i < N; ++i) fb[i] = (uint8_t)rnd();
    else if (kind == 1) fb[0] ^= 1;
    else if (kind == 2) fb[N - 1] ^= 0x80;
    else if (kind == 3) fb[rnd() % N] ^= 4;
    // kinds 4, 6, 7: the same bytes again
    const bool plane_on = (t / 24) % 3 != 1;           // on, off, on
    if (plane_on && (kind == 0 || kind == 2 || kind == 6)) for (int i = 0; i < N; ++i) pl[i] = (uint8_t)(rnd() % 3 == 0 ? rnd() : 255);
    else if (plane_on && kind == 3) pl[N - 1] ^= 1;
    else if (plane_on && kind == 4) pl[0] ^= 1;
    // the reference: the old byte loops
    bool changed = false;
    if (plane_on != rplane) { rplane = plane_on; changed = true; if (!plane_on) std::fill(rpl.begin(), rpl.end(), 255); }
    if (plane_on) for (int i = 0; i < N; ++i) if (rpl[i] != pl[i]) { rpl[i] = pl[i]; changed = true; }
    for (int i = 0; i < N; ++i) if (rfb[i] != fb[i]) { rfb[i] = fb[i]; changed = true; }
    const bool want = changed || !rhave;
    rhave = true;
    const int before = ks.draws;
    const bool got = m.draw(fb.data(), 100, plane_on ? pl.data() : nullptr);
    ++turns;
    if (got != want || (ks.draws != before) != want) ++bad;
    if (got) { ++drawn; if (ks.fb != rfb || ks.had_plane != plane_on || (plane_on && ks.plane != rpl)) ++bad; }
  }
  ok(bad == 0 && drawn > 100 && drawn < turns, "draw(): memcmp check presents in the same turns, with the same stored picture, as the byte loop (" + std::to_string(drawn) + "/" + std::to_string(turns) + ")");
}

// ---- DisplayGl on a recording GLES2 table ---------------------------------------------------------------------------------------
static uint32_t fbits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
static bool float_match(const std::string& name, float got, float want) {
  const uint32_t x = fbits(got), y = fbits(want);
  if (x == y) return true;
  if (name == "u_w" || name == "u_w0")   // exp() in libm and in V8 may differ by one double ulp, which can show as one float ulp
    return (x > y ? x - y : y - x) <= 1 && (x >> 31) == (y >> 31);
  return false;
}
static std::vector<uint8_t> decode_rle(const jl::Value& rle) {
  std::vector<uint8_t> o;
  for (const jl::Value& r : rle.a) o.insert(o.end(), (size_t)r.at(1).i(), (uint8_t)r.at(0).i());
  return o;
}
static int preset_index(const std::string& name) {
  for (int i = 0; i < kPresetCount; ++i) if (name == kPresets[i].name) return i;
  return -1;
}
static std::string joined(const std::vector<std::string>& v) { std::string s; for (const auto& x : v) s += (s.empty() ? "" : "; ") + x; return s; }
static void check_no_leaks(rec::Rec& R, const std::string& ctx) {
  ok(R.live_tex.empty() && R.live_fbo.empty() && R.live_prog.empty() && R.live_shader.empty() && R.live_buf.empty(),
     ctx + ": every GL object is deleted (tex " + std::to_string(R.live_tex.size()) + " fbo " + std::to_string(R.live_fbo.size()) + " prog " +
         std::to_string(R.live_prog.size()) + " shader " + std::to_string(R.live_shader.size()) + " buf " + std::to_string(R.live_buf.size()) + ")");
}

static void check_gl_passes(const jl::Value& N) {
  std::map<std::string, std::vector<uint8_t>> bufs, pals;
  for (const auto& b : N.at("buffers").o) bufs[b.first] = decode_rle(b.second);
  for (const auto& p : N.at("palettes").o) pals[p.first] = unhex(p.second.s);
  const jl::Value& list = N.at("passes");
  ok(list.size() >= 11, "pass vectors: scenarios");
  {
    const std::vector<float> v = vertices();
    ok((int)v.size() == N.at("vertices").at("n").i() && fnv1a32((const uint8_t*)v.data(), v.size() * 4) == (uint32_t)N.at("vertices").at("fnv").n, "vertices() equals EPD.vertices");
  }
  size_t compared = 0;
  for (const jl::Value& sc : list.a) {
    const std::string name = "passes:" + sc.at("name").s;
    rec::Rec R;
    rec::g = &R;
    for (const jl::Value& f : sc.at("fail").a) R.fail_status.insert(f.i());
    DisplayGl dg;
    dg.set_halo_cpu(false);   // these tests record the GPU passes
    std::string err;
    ok(dg.init(rec::table(), err), name + " init: " + err);
    ok(dg.info().bloom_ok == (sc.at("fail").size() == 0), name + " bloom_ok follows the targets' completeness");
    gl::GLuint their[3] = {0, 0, 0};   // a shader's picture: the index, the light, and the cells where it makes them too
    const gl::Gles2 raw = rec::table();
    for (int i = 0; i < 3; ++i) {
      raw.GenTextures(1, &their[i]);
      R.theirs[their[i]] = i == 2 ? "cells" : i ? "their_lvl" : "their_idx";
      rec::Tex& t = R.tex[their[i]];
      t.wrap_s = t.wrap_t = (int)gl::CLAMP_TO_EDGE;
      t.min = t.mag = (int)gl::NEAREST;
    }
    int step = 0;
    for (const jl::Value& op : sc.at("steps").a) {
      R.step = step++;
      const std::string& k = op.at("op").s;
      if (k == "pal") dg.set_palette(pals[op.at("pal").s].data());
      else if (k == "look") dg.set_look(effective_preset(kPresets[preset_index(op.at("preset").s)], op.at("level").i()), op.at("floor").i());
      else {
        DrawState st;
        st.level = op.at("level").i(); st.s = op.at("s").i(); st.fx = op.at("fx").b; st.glow = op.at("glow").n; st.gain = op.at("gain").n;
        if (k == "gpu") {
          if (op.at("fuse").b) dg.set_p0_hook([&](unsigned, double) { return their[2]; }); else dg.set_p0_hook(nullptr);
          dg.draw_gpu(st, their[0], op.at("lvl").b ? their[1] : 0, op.at("glows").b);
        } else {
          const bool pl = op.at("plane").kind != jl::Value::Null;
          st.plane = pl;
          dg.draw(st, bufs[op.at("fb").s].data(), pl ? bufs[op.at("plane").s].data() : nullptr);
        }
        dg.present(0, 160 * st.s, 144 * st.s, 0, 0, 160 * st.s, 144 * st.s, true);   // display.js draws into its canvas: a bare window of that size
      }
    }
    const jl::Value& want = sc.at("draws");
    ok(R.draws.size() == want.size(), name + ": " + std::to_string(R.draws.size()) + " draws, want " + std::to_string(want.size()));
    for (size_t i = 0; i < R.draws.size() && i < want.size(); ++i) {
      const rec::DrawRec& d = R.draws[i];
      const jl::Value& w = want.at(i);
      const std::string cx = name + " draw " + std::to_string(i) + " (step " + std::to_string(w.at("step").i()) + " " + w.at("prog").s + " -> " + w.at("t").s + ")";
      ++compared;
      ok(d.step == w.at("step").i(), cx + ": step " + std::to_string(d.step));
      ok(d.target == (w.at("t").s == "canvas" ? "window" : w.at("t").s), cx + ": target " + d.target);
      ok(d.prog == w.at("prog").s, cx + ": program " + d.prog);
      ok(d.vp[0] == w.at("vp").at(0).i() && d.vp[1] == w.at("vp").at(1).i() && d.vp[2] == w.at("vp").at(2).i() && d.vp[3] == w.at("vp").at(3).i(),
         cx + ": viewport " + std::to_string(d.vp[0]) + "," + std::to_string(d.vp[1]) + "," + std::to_string(d.vp[2]) + "," + std::to_string(d.vp[3]));
      ok(d.smp.size() == w.at("smp").size(), cx + ": sampler count");
      for (const auto& e : w.at("smp").o) {
        const auto it = d.smp.find(e.first);
        ok(it != d.smp.end() && it->second.first == e.second.at(0).i() && it->second.second == e.second.at(1).s,
           cx + ": sampler " + e.first + (it == d.smp.end() ? " missing" : " unit " + std::to_string(it->second.first) + " holds " + it->second.second));
      }
      ok(d.f.size() == w.at("f").size(), cx + ": float uniform count " + std::to_string(d.f.size()) + " want " + std::to_string(w.at("f").size()));
      for (const auto& e : w.at("f").o) {
        const auto it = d.f.find(e.first);
        bool good = it != d.f.end() && it->second.size() == e.second.size();
        for (size_t k = 0; good && k < it->second.size(); ++k) good = float_match(e.first, it->second[k], (float)e.second.at(k).n);
        ok(good, cx + ": uniform " + e.first + (it == d.f.end() || it->second.empty() ? "" : " got " + std::to_string(it->second[0]) + " want " + std::to_string(e.second.at(0).n)));
      }
      jl::Value wu = w.at("up");
      for (size_t k = 0; k < wu.a.size();) {   // the planes: here only the rows that changed are sent; what the first pass reads is the whole plane that display.js sent
        const std::string role = wu.a[k].at(0).s;
        if (role != "idx" && role != "lvl") { ++k; continue; }
        ok(d.holds.count(role) && d.holds.at(role) == (uint32_t)wu.a[k].at(4).n, cx + ": the " + role + " texture holds the plane");
        wu.a.erase(wu.a.begin() + (long)k);
      }
      ok(d.up.size() == wu.size(), cx + ": " + std::to_string(d.up.size()) + " uploads, want " + std::to_string(wu.size()));
      for (size_t k = 0; k < d.up.size() && k < wu.size(); ++k)
        ok(d.up[k].role == wu.at(k).at(0).s && d.up[k].fmt == wu.at(k).at(1).s && d.up[k].w == wu.at(k).at(2).i() && d.up[k].h == wu.at(k).at(3).i() &&
               d.up[k].fnv == (uint32_t)wu.at(k).at(4).n,
           cx + ": upload " + std::to_string(k) + " (" + d.up[k].role + ")");
    }
    ok(R.lint.empty(), name + " strict GLES2 lint: " + joined(R.lint));
    ok(R.counts["Disable"] == 5 && R.disabled == std::set<unsigned>({gl::DITHER, gl::BLEND, gl::DEPTH_TEST, gl::SCISSOR_TEST, gl::CULL_FACE}),
       name + ": init disables DITHER, BLEND, DEPTH_TEST, SCISSOR_TEST and CULL_FACE");
    dg.destroy();
    raw.DeleteTextures(3, their);
    check_no_leaks(R, name);
  }
  ok(compared > 100, "pass vectors compare many draws (" + std::to_string(compared) + ")");
  rec::g = nullptr;
}

// The halo on the processor: a picture in memory takes no small pass. It uploads the cells (160x144) and, only when something glows, the halo (80x72),
// and the one pass that draws is the window (win with the halo, flat without). The GPU way of the same pictures is the vectors above.
static void check_gl_cpu_halo() {
  rec::Rec R;
  rec::g = &R;
  DisplayGl dg;
  dg.set_halo_cpu(true);
  std::string err;
  ok(dg.init(rec::table(), err), "cpu halo: init " + err);
  uint8_t pal[64];
  for (int i = 0; i < 64; ++i) pal[i] = uint8_t(i * 5 + 9);
  dg.set_palette(pal);
  dg.set_look(kPresets[kDefaultPreset], 0);
  std::vector<uint8_t> glow(160 * 144, 12), calm(160 * 144, 1);   // colour 12 has glow 64 in the console's table, colour 1 none
  for (int pass = 0; pass < 3; ++pass) {
    R.draws.clear();
    R.step = pass;
    const int subs = R.counts["TexSubImage2D"];
    DrawState st;
    st.level = 100; st.s = 3; st.fx = pass != 2;
    dg.draw(st, pass == 1 ? calm.data() : glow.data(), nullptr);
    dg.present(0, 480, 432, 0, 0, 480, 432, true);
    const std::string what = std::string("cpu halo, picture ") + std::to_string(pass);
    ok(R.draws.size() == 1, what + ": one pass in all, not " + std::to_string(R.draws.size()));
    if (R.draws.size() == 1) {
      const std::string want = pass == 0 ? "win" : "flat";   // a glowing picture with FX on; the plain one without a glow or with FX off
      ok(R.draws[0].prog == want, what + ": the pass is " + want + ", not " + R.draws[0].prog);
      const int n_up = R.counts["TexSubImage2D"] - subs;
      ok(n_up == (pass == 0 ? 2 : 1), what + ": uploads " + std::to_string(n_up));
    }
  }
  ok(R.lint.empty(), "cpu halo: strict GLES2 lint: " + joined(R.lint));
  dg.destroy();
  check_no_leaks(R, "cpu halo");
  rec::g = nullptr;
}

static void check_gl_programs() {
  rec::Rec R;
  rec::g = &R;
  DisplayGl dg;
  dg.set_halo_cpu(false);   // these tests record the GPU passes
  std::string err;
  ok(dg.init(rec::table(), err), "programs: init " + err);
  std::map<std::string, int> roles;
  for (auto& kv : R.prog) {
    const rec::ProgSt& p = kv.second;
    ok(p.attr0 == 1, "program " + p.role + ": a_pos is bound to location 0");
    ++roles[p.role];
    if (p.role == "blit") {
      ok(p.fs.compare(0, glsl::kHEADLen, glsl::kHEAD) == 0 && p.fs.find("precision", glsl::kHEADLen) == std::string::npos,
         "the blit fragment shader starts with display.js's precision header (no bare mediump)");
    } else {
      ok(p.vs == (p.role == "win" || p.role == "flat" ? glsl::kVS_WIN : glsl::kVS), "program " + p.role + ": the vertex shader is the generated display.js one");
    }
  }
  ok(roles == std::map<std::string, int>({{"first", 1}, {"across", 1}, {"down", 1}, {"win", 1}, {"flat", 1}, {"blit", 1}}),
     "init links the five display.js programs (generated GLSL byte for byte) and the blit program");
  ok(R.counts["GenTextures"] == 9 && R.counts["GenFramebuffers"] == 3 && R.counts["CheckFramebufferStatus"] == 3, "init: 9 textures, 3 targets, 3 completeness checks");
  ok(dg.info().renderer == "rec renderer" && dg.info().version == "OpenGL ES 2.0 rec" && dg.info().highp && dg.info().max_tex == 4096 && dg.info().bloom_ok &&
         dg.info().init_gl_error == 0,
     "info()");
  ok(R.lint.empty(), "init lint: " + joined(R.lint));
  dg.destroy();
  dg.destroy();
  check_no_leaks(R, "programs");

  // a shader that does not compile: init fails with the driver's log and leaves nothing behind
  rec::Rec R2;
  rec::g = &R2;
  R2.compile_ok = false;
  DisplayGl d2;
  d2.set_halo_cpu(false);   // these tests record the GPU passes
  ok(!d2.init(rec::table(), err) && err.find("bad shader") != std::string::npos && !d2.ready(), "a shader compile failure fails init with the log: " + err);
  check_no_leaks(R2, "compile failure");
  d2.destroy();

  // no target for the cells: init fails (the caller draws the flat screen) and leaves nothing behind
  rec::Rec R4;
  rec::g = &R4;
  R4.fail_status.insert(0);
  DisplayGl d4;
  d4.set_halo_cpu(false);   // these tests record the GPU passes
  ok(!d4.init(rec::table(), err) && err.find("incomplete") != std::string::npos && !d4.ready(), "an incomplete cells target fails init: " + err);
  check_no_leaks(R4, "cells target");
  d4.destroy();

  // a table with any entry missing fails before the first call
  int nulls = 0;
#define EMBER_TEST_NULL(name, ret, args)                                                                                         \
  {                                                                                                                              \
    rec::Rec R3;                                                                                                                 \
    rec::g = &R3;                                                                                                                \
    gl::Gles2 t = rec::table();                                                                                                  \
    t.name = nullptr;                                                                                                            \
    DisplayGl d3;                                                                                                                \
    std::string e3;                                                                                                              \
    ok(!d3.init(t, e3) && !e3.empty() && R3.log.empty(), "init refuses a table without " #name);                                 \
    ++nulls;                                                                                                                     \
  }
  EMBER_GLES2_FUNCS(EMBER_TEST_NULL)
#undef EMBER_TEST_NULL
  ok(nulls >= 45, "the table lists every entry point DisplayGl needs");
  {  // load(): names the entries the loader cannot resolve
    gl::Gles2 t;
    std::string missing;
    auto all = [](const char*, void*) -> void* { return (void*)&check_gl_programs; };
    ok(t.load(all, nullptr, missing) && missing.empty() && t.complete(), "Gles2::load resolves every entry");
    auto most = [](const char* n, void*) -> void* { return std::strcmp(n, "glReadPixels") && std::strcmp(n, "glViewport") ? (void*)&check_gl_programs : nullptr; };
    gl::Gles2 u;
    ok(!u.load(most, nullptr, missing) && missing == "glReadPixels glViewport" && !u.complete(), "Gles2::load reports the missing names: " + missing);
  }
  rec::g = nullptr;
}

static std::string slurp(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}
static void check_gl_sources(const std::string& repo) {
  for (const char* f : {"display_gl.cpp", "display_gl.hpp", "gles2_lite.hpp"}) {
    const std::string t = slurp(repo + "/console/display/" + f);
    ok(t.size() > 500, std::string(f) + " is readable");
    for (const char* bad : {"#include <SDL", "#include \"SDL", "#include <EGL", "#include <GL", "#include <GLES", "#include <OpenGL", "glGenerateMipmap", "GenerateMipmap"})
      ok(t.find(bad) == std::string::npos, std::string(f) + " has no " + bad);
    if (std::strcmp(f, "gles2_lite.hpp") == 0) continue;
    // no direct gl* call: everything goes through the table (g_.Name)
    for (size_t i = 0; i + 3 < t.size(); ++i)
      if (t[i] == 'g' && t[i + 1] == 'l' && t[i + 2] >= 'A' && t[i + 2] <= 'Z' && (i == 0 || !(std::isalnum((unsigned char)t[i - 1]) || t[i - 1] == '_' || t[i - 1] == '.'))) {
        size_t j = i + 2;
        while (j < t.size() && std::isalnum((unsigned char)t[j])) ++j;
        ok(t[j] != '(', std::string(f) + " calls " + t.substr(i, j - i) + " directly");
      }
  }
}

static void check_gl_present() {
  struct Case { const char* name; int W, H, x, y, w, h, s; };
  const ember::shell::ShellLayout full = ember::shell::layout_shell(ember::shell::Border::Full, 1080, 1920, false);
  ok(full.mode == ember::shell::Mode::Full && full.cells >= 2, "the 1080x1920 full layout is a shell with a scaled screen");
  const Case cases[] = {{"handheld 640x480", 640, 480, 80, 24, 480, 432, 3},
                        {"full 1080x1920", 1080, 1920, full.screen.x, full.screen.y, full.screen.w, full.screen.h, full.cells}};
  static uint8_t pal[64];
  for (int i = 0; i < 64; ++i) pal[i] = (uint8_t)(i * 5 + 40);
  static uint8_t fb[160 * 144];
  for (int i = 0; i < 160 * 144; ++i) fb[i] = (uint8_t)(i % 16);
  for (const Case& c : cases) {
    const std::string name = std::string("present ") + c.name;
    ok(c.w == 160 * c.s && c.h == 144 * c.s, name + ": the screen rect is 160s x 144s");
    rec::Rec R;
    rec::g = &R;
    DisplayGl dg;
    dg.set_halo_cpu(false);   // these tests record the GPU passes
    std::string err;
    ok(dg.init(rec::table(), err), name + " init " + err);
    std::vector<uint32_t> border((size_t)c.W * c.H);
    for (size_t i = 0; i < border.size(); ++i) border[i] = (uint32_t)(i * 2654435761u);
    ok(dg.set_border(border.data(), c.W, c.H) && dg.has_border(), name + ": set_border");
    dg.set_palette(pal);
    dg.set_look(kPresets[kDefaultPreset], 0);
    DrawState st;
    st.s = c.s;
    dg.draw(st, fb, nullptr);
    const size_t small = R.draws.size();
    ok(small == 3 && R.draws.back().prog == "down", name + ": draw() makes the three small passes only");
    dg.present(0, c.W, c.H, c.x, c.y, c.w, c.h, true);
    // the picture goes straight into its rect of the window ...
    ok(R.draws.size() == small + 1 && dg.composite_scale() == 0, name + ": one draw more, and no composite");
    if (R.draws.size() == small + 1) {
      const rec::DrawRec& d = R.draws.back();
      ok(d.target == "window" && d.vp[0] == c.x && d.vp[1] == c.H - (c.y + c.h) && d.vp[2] == c.w && d.vp[3] == c.h,
         name + ": the picture's viewport is (x, H-(y+h), w, h) = " + std::to_string(d.vp[0]) + "," + std::to_string(d.vp[1]) + "," + std::to_string(d.vp[2]) + "," + std::to_string(d.vp[3]));
    }
    // ... and the border only where the picture is not: every window pixel is painted once
    std::vector<uint8_t> seen((size_t)c.W * c.H, 0);
    for (int y = 0; y < c.h; ++y) for (int x = 0; x < c.w; ++x) seen[(size_t)(c.y + y) * c.W + c.x + x] = 1;
    bool texel = true;
    for (const rec::BlitRec& b : R.blits) {
      ok(b.tex == "border" && b.fbo == 0, name + ": a border strip goes into the window");
      ok(b.clear[0] == 11.0f / 255.0f && b.clear[1] == 14.0f / 255.0f && b.clear[2] == 20.0f / 255.0f && b.clear[3] == 1.0f, name + ": cleared to the bare colour");
      for (int j = 0; j < b.vp[3]; ++j)
        for (int i = 0; i < b.vp[2]; ++i) {
          const int X = b.vp[0] + i, Y = c.H - 1 - (b.vp[1] + j);   // the window pixel, y down
          ++seen[(size_t)Y * c.W + X];
          const double u = ((i + 0.5) / b.vp[2] * b.xf[0] + b.xf[2]) * c.W, v = ((j + 0.5) / b.vp[3] * b.xf[1] + b.xf[3]) * c.H;
          if (std::fabs(u - X - 0.5) > 0.01 || std::fabs(v - Y - 0.5) > 0.01) texel = false;
        }
    }
    bool once = true;
    for (uint8_t n : seen) once = once && n == 1;
    ok(once, name + ": the picture and the border strips cover every window pixel exactly once");
    ok(texel, name + ": each border pixel shows its own texel (row 0 = the window's top)");
    // a rect that is not a whole multiple goes through the composite, LINEAR
    R.blits.clear();
    dg.present(0, c.W, c.H, c.x, c.y, c.w - 7, c.h - 6, false);
    ok(dg.composite_scale() == c.s && R.draws.back().target == "canvas" && R.draws.back().vp[2] == 160 * c.s && R.draws.back().vp[3] == 144 * c.s, name + ": resampled: the composite is 160s x 144s");
    ok(!R.blits.empty() && R.blits.back().tex == "canvas" && R.blits.back().fbo == 0 && R.blits.back().vp[2] == c.w - 7 && R.blits.back().vp[3] == c.h - 6 &&
           R.blits.back().min_filter == (int)gl::LINEAR && R.blits.back().mag_filter == (int)gl::LINEAR && R.blits.back().xf[0] == 1 && R.blits.back().xf[1] == 1,
       name + ": resampled: the composite is blitted LINEAR, not flipped");
    dg.clear_border();
    R.blits.clear();
    dg.present(0, c.W, c.H, c.x, c.y, c.w, c.h, true);
    ok(R.blits.empty() && R.draws.back().target == "window", name + ": without a border only the picture is drawn");
    // update_border_rect: the rect arrives as a tight sub-image
    ok(dg.set_border(border.data(), c.W, c.H), name + ": set_border again (a size-matched re-upload)");
    const size_t ups0 = R.border_ups.size();
    ok(dg.update_border_rect(border.data(), c.W, 10, 20, 50, 60), name + ": update_border_rect");
    if (R.border_ups.size() == ups0 + 1) {
      std::vector<uint32_t> tight;
      for (int y = 20; y < 60; ++y) for (int x = 10; x < 50; ++x) tight.push_back(border[(size_t)y * c.W + x]);
      const rec::BorderUp& u = R.border_ups.back();
      ok(u.x == 10 && u.y == 20 && u.w == 40 && u.h == 40 && u.fnv == fnv1a32((const uint8_t*)tight.data(), tight.size() * 4), name + ": the border rect is uploaded from a tight copy");
    } else {
      ok(false, name + ": update_border_rect uploads once");
    }
    ok(!dg.update_border_rect(border.data(), c.W, 10, 20, 10, 60) && !dg.update_border_rect(border.data(), c.W, -1, 0, 5, 5) &&
           !dg.update_border_rect(border.data(), c.W, 0, 0, c.W + 1, 5) && !dg.update_border_rect(border.data(), c.W - 1, 0, 0, 5, 5),
       name + ": empty, negative and oversized rects are refused");
    ok(R.lint.empty(), name + " strict GLES2 lint: " + joined(R.lint));
    dg.destroy();
    check_no_leaks(R, name);
  }
  rec::g = nullptr;
}

static void check_gl_edges() {
  uint8_t pal[64] = {};
  static uint8_t fb[160 * 144];
  std::string err;
  {  // a border bigger than GL_MAX_TEXTURE_SIZE, or an upload that raises a GL error: no border, the caller falls back to bare
    rec::Rec R;
    rec::g = &R;
    DisplayGl dg;
    dg.set_halo_cpu(false);   // these tests record the GPU passes
    ok(dg.init(rec::table(), err), "edges init");
    static uint32_t px[64 * 64];
    ok(!dg.set_border(px, 5000, 64) && !dg.has_border() && !dg.set_border(px, 64, 5000) && !dg.set_border(px, 0, 4) && !dg.set_border(nullptr, 64, 64),
       "set_border refuses a window above GL_MAX_TEXTURE_SIZE, an empty one and no pixels");
    R.error_on_teximage = true;
    ok(!dg.set_border(px, 64, 64) && !dg.has_border(), "set_border fails when the upload raises a GL error");
    ok(dg.set_border(px, 64, 64) && dg.has_border() && dg.set_border(px, 32, 32), "set_border works again, and re-uploads at a new size");
    ok(!dg.update_border_rect(px, 64, 0, 0, 4, 4), "update_border_rect refuses a rect for a different width");
    // read_pixels flips the rows to top-down: the stub's row r (bottom-up) holds r + 1
    std::vector<uint8_t> out;
    ok(dg.read_pixels(0, 3, 5, 4, 3, out) && out.size() == 48 && out[0] == 3 && out[16] == 2 && out[32] == 1 && out[47] == 1, "read_pixels returns top-down rows");
    ok(!dg.read_pixels(0, 0, 0, 0, 3, out), "read_pixels refuses an empty rect");
    ok(R.lint.empty(), "edges lint: " + joined(R.lint));
    dg.destroy();
    check_no_leaks(R, "edges");
  }
  {  // a composite that does not fit the texture limit, and one whose framebuffer is incomplete: draw() draws nothing
    rec::Rec R;
    rec::g = &R;
    R.max_tex = 400;
    DisplayGl dg;
    dg.set_halo_cpu(false);   // these tests record the GPU passes
    ok(dg.init(rec::table(), err), "small max_tex init");
    DrawState st;
    st.s = 3;
    ok(!dg.ensure_composite(3) && !dg.ensure_composite(0) && dg.ensure_composite(2) && dg.composite_scale() == 2, "ensure_composite refuses a size above GL_MAX_TEXTURE_SIZE");
    dg.set_palette(pal);
    dg.set_look(kPresets[1], 0);
    dg.present(0, 480, 432, 0, 0, 480, 432, true);
    ok(R.draws.empty() && R.blits.empty(), "present() before the first draw() only clears");
    dg.draw(st, fb, nullptr);
    const size_t n = R.draws.size();
    dg.present(0, 500, 450, 0, 0, 500, 450, false);
    ok(R.draws.size() == n && R.blits.empty(), "a resampled picture whose composite does not fit is left out");
    dg.present(0, 480, 432, 0, 0, 480, 432, true);
    ok(R.draws.size() == n + 1 && R.draws.back().target == "window" && R.draws.back().vp[2] == 480, "the direct picture needs no texture of its size");
    st.s = 0;
    dg.draw(st, fb, nullptr);
    ok(R.draws.size() == n + 1, "draw() at scale 0 draws nothing");
    dg.destroy();
    check_no_leaks(R, "small max_tex");
  }
  {
    rec::Rec R;
    rec::g = &R;
    R.fail_status.insert(3);   // the 4th check = the composite (after first, across, down)
    DisplayGl dg;
    dg.set_halo_cpu(false);   // these tests record the GPU passes
    ok(dg.init(rec::table(), err) && dg.info().bloom_ok, "incomplete-composite init");
    DrawState st;
    st.s = 3;
    ok(!dg.ensure_composite(3) && dg.composite_scale() == 0, "an incomplete composite framebuffer is reported");
    dg.draw(st, fb, nullptr);
    const size_t n = R.draws.size();
    dg.present(0, 640, 480, 80, 24, 500, 450, false);
    ok(R.draws.size() == n && R.blits.empty(), "nothing is drawn and no stale composite is blitted");
    ok(dg.ensure_composite(1) && dg.composite_scale() == 1, "another size can still be made");
    dg.destroy();
  }
  {  // set_palette / set_look before init are kept and uploaded by init
    rec::Rec R;
    rec::g = &R;
    DisplayGl dg;
    dg.set_halo_cpu(false);   // these tests record the GPU passes
    uint8_t p2[64];
    for (int i = 0; i < 64; ++i) p2[i] = (uint8_t)(255 - i);
    dg.set_palette(p2);
    dg.set_look(kPresets[2], 10);
    ok(R.log.empty(), "set_palette / set_look before init make no GL call");
    ok(dg.init(rec::table(), err), "late init");
    uint8_t lut[kLutBytes];
    build_lut(p2, kPresets[2], 10, lut);
    DrawState st;
    st.s = 1;
    dg.draw(st, fb, nullptr);
    ok(!R.draws.empty() && !R.draws[0].up.empty() && R.draws[0].up[0].role == "lut" && R.draws[0].up[0].fnv == fnv1a32(lut, kLutBytes), "init uploads the palette and look set before it");
    dg.destroy();
  }
  rec::g = nullptr;
}


// Cart palettes (plan_CART_PALETTES 3.2, 3.3): glow bytes in the table, and the model's Calm slew, one draw and one table per change.
struct CountSink : Sink {
  int draws = 0, looks = 0, pals = 0, lut_given = 0;
  void set_palette(const uint8_t*, const uint8_t*, bool) override { ++pals; }
  void set_look(const PresetDef&, int, const uint8_t* lut) override { ++looks; if (lut) ++lut_given; }
  void draw(const DrawState&, const uint8_t*, const uint8_t*) override { ++draws; }
};
static void check_palettes(const jl::Value& V) {
  static uint8_t lut[kLutBytes];
  uint8_t pal0[64];
  for (int i = 0; i < 16; ++i)
    for (int k = 0; k < 4; ++k) pal0[i * 4 + k] = (uint8_t)V.at("palette").at(i).at(k).i();
  const jl::Value& G = V.at("glowLuts");
  ok(G.o.size() >= 40, "glow vectors present (" + std::to_string(G.o.size()) + ")");
  for (const auto& e : G.o) {
    const jl::Value& g = e.second;
    uint8_t glow[32], pal[64];
    for (int i = 0; i < 32; ++i) glow[i] = (uint8_t)g.at("glow").at(i).i();
    if (g.at("pal").kind == jl::Value::Null) std::memcpy(pal, pal0, 64);
    else for (int i = 0; i < 16; ++i) for (int k = 0; k < 4; ++k) pal[i * 4 + k] = (uint8_t)g.at("pal").at(i).at(k).i();
    int look = 0;
    ok(parse_look(g.at("look").s, look), "glow vector look " + e.first);
    build_lut(pal, kPresets[look], g.at("floor").i(), lut, glow);
    bool rows = true;
    for (const jl::Value& r : V.at("rows").a) if (hex(lut + r.i() * 64, 64) != g.at("rows").at(std::to_string(r.i())).s) rows = false;
    ok(fnv1a32(lut, kLutBytes) == (uint32_t)g.at("fnv").n && rows, "glow vector " + e.first);
  }
  {  // the default glow is what a null glow means, and one value off is a different table
    static uint8_t a[kLutBytes], b[kLutBytes];
    int same = 0;
    for (int p = 0; p < kPresetCount; ++p) for (int f = 0; f <= 100; ++f) {
      build_lut(pal0, kPresets[p], f, a);
      build_lut(pal0, kPresets[p], f, b, kDefaultGlow);
      same += std::memcmp(a, b, kLutBytes) == 0;
    }
    ok(same == 303, "the default glow is the null glow for all 303 looks x floors");
    uint8_t g[32];
    std::memcpy(g, kDefaultGlow, 32);
    g[12] = 65;
    build_lut(pal0, kPresets[2], 0, a);
    build_lut(pal0, kPresets[2], 0, b, g);
    ok(std::memcmp(a, b, kLutBytes) != 0, "control: one glow value off by one changes the table");
  }
  uint8_t dark[64], white[64], fb[160 * 144];
  for (int i = 0; i < 16; ++i) { const uint8_t d[4] = {10, 10, 20, 255}, w[4] = {250, 250, 240, 255}; std::memcpy(dark + i * 4, d, 4); std::memcpy(white + i * 4, w, 4); }
  std::memset(fb, 1, sizeof fb);
  {  // Calm: each channel moves by at most 16 per frame, one table per step, the model hands its table to the sink
    CountSink s;
    ScreenModel m(s);
    m.set_palette(dark);
    m.set_calm(true);
    m.draw(fb, 100, nullptr);
    s.draws = 0;
    const int b0 = m.lut_builds();
    ok(m.sync_palette(white, kDefaultGlow, false) && s.draws == 0, "sync_palette marks the frame and does not draw");
    int frames = 0, step = 0;
    uint8_t prev[64];
    std::memcpy(prev, m.shown_palette(), 64);
    while (frames < 400 && m.draw(fb, 100, nullptr)) {
      ++frames;
      for (int i = 0; i < 64; ++i) if ((i & 3) != 3) step = std::max(step, std::abs((int)m.shown_palette()[i] - (int)prev[i]));
      std::memcpy(prev, m.shown_palette(), 64);
    }
    ok(step == 16 && frames >= 15 && frames < 400, "Calm: a dark-to-white change moves each channel at most 16 per frame (max " + std::to_string(step) + ", " + std::to_string(frames) + " frames)");
    ok(std::memcmp(m.shown_palette(), white, 64) == 0, "Calm: the palette arrives");
    ok(s.draws == frames && m.lut_builds() - b0 == 15, "one draw per presented frame and 15 table builds (" + std::to_string(s.draws) + ", " + std::to_string(m.lut_builds() - b0) + ")");
    ok(s.lut_given == s.looks, "the sink is always handed the model's table");
    ok(!m.draw(fb, 100, nullptr), "settled: nothing draws");
  }
  {  // Calm off, and a cold start with Calm on, adopt at once; the same without snap does not
    CountSink s;
    ScreenModel m(s);
    m.set_palette(dark);
    m.draw(fb, 100, nullptr);
    s.draws = 0;
    const int b0 = m.lut_builds();
    m.sync_palette(white, kDefaultGlow, false);
    ok(m.draw(fb, 100, nullptr) && s.draws == 1 && m.lut_builds() - b0 == 1 && !std::memcmp(m.shown_palette(), white, 64), "Calm off: one draw and one table for a palette change");
    CountSink s2;
    ScreenModel m2(s2);
    m2.set_palette(dark);
    m2.set_calm(true);
    m2.draw(fb, 100, nullptr);
    m2.sync_palette(white, kDefaultGlow, false);
    ok(!std::memcmp(m2.shown_palette(), dark, 64), "control: Calm without snap keeps the old colours until a frame is drawn");
    m2.sync_palette(white, kDefaultGlow, true);
    ok(!std::memcmp(m2.shown_palette(), white, 64), "a cold start snaps with Calm on");
    CountSink s3;
    ScreenModel m3(s3);
    m3.set_palette(dark);
    m3.set_calm(true);
    m3.draw(fb, 100, nullptr);
    m3.sync_palette(white, kDefaultGlow, false);
    m3.set_calm(false);
    ok(!std::memcmp(m3.shown_palette(), white, 64), "turning Calm off ends a slew");
  }
  {  // 60 frames, 60 palettes: 60 draws and 60 tables
    CountSink s;
    ScreenModel m(s);
    m.set_palette(dark);
    m.draw(fb, 100, nullptr);
    s.draws = 0;
    const int b0 = m.lut_builds();
    for (int f = 0; f < 60; ++f) {
      uint8_t p[64];
      std::memcpy(p, dark, 64);
      p[4] = (uint8_t)(11 + f);
      m.sync_palette(p, kDefaultGlow, false);
      m.draw(fb, 100, nullptr);
    }
    ok(s.draws == 60 && m.lut_builds() - b0 == 60, "60 frames with 60 palettes: 60 draws and 60 tables (" + std::to_string(s.draws) + ", " + std::to_string(m.lut_builds() - b0) + ")");
    uint8_t g[32];
    std::memcpy(g, kDefaultGlow, 32);
    g[2] = 48;
    ok(m.sync_palette(m.shown_palette(), g, false) && m.draw(fb, 100, nullptr), "a glow change alone draws");
    ok(!m.sync_palette(m.shown_palette(), g, false) && !m.draw(fb, 100, nullptr), "the same colours and glow again draw nothing");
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
  check_halo_compute_wanted();
  check_palettes(V);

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
  {   // the weights of the halo's level 2: each row adds up to one, is the mirror of the row at the other edge, and says what the steps it stands for say (spelled out here once more)
    for (int p = 0; p < kPresetCount; ++p) {
      std::vector<uint8_t> t((size_t)kHaloTableW * kHaloTableH * 4);
      halo_table(kPresets[p].sig1, kPresets[p].sig2, t.data());
      auto w = [&](int row, int k) { const uint8_t* q = &t[size_t(row) * kHaloTableW * 4 + size_t(k) * 2]; return q[0] * 256 + q[1]; };
      bool sums = true, mirror = true;
      double off = 0;
      double a[5], b[5];
      gauss9(kPresets[p].sig1, a);
      gauss9(kPresets[p].sig2, b);
      for (int down = 0; down < 2; ++down) {
        const int n = down ? 72 : 80, rows = down ? 72 : 40, base = down ? 40 : 0;
        for (int r = 0; r < rows; ++r) {
          int sum = 0;
          const int first = down ? r - 12 + (r & 1) : 2 * r - 11, first_m = down ? rows - 1 - r - 12 + ((rows - 1 - r) & 1) : 2 * (rows - 1 - r) - 11;
          std::vector<double> full(size_t(n), 0.0);   // one light at texel e, through the steps: level 1, pairs, level 2, and (down) between the rows
          for (int e = 0; e < n; ++e) {
            std::vector<double> l1(size_t(n), 0.0), l2(size_t(n / 2), 0.0);
            for (int i = 0; i < n; ++i) for (int k = -4; k <= 4; ++k) if (std::clamp(i + k, 0, n - 1) == e) l1[size_t(i)] += a[std::abs(k)];
            for (int i = 0; i < n / 2; ++i)
              for (int k = -4; k <= 4; ++k) {
                if (down) { const int c = std::clamp(i + k, 0, n / 2 - 1); l2[size_t(i)] += b[std::abs(k)] * 0.5 * (l1[size_t(2 * c)] + l1[size_t(2 * c + 1)]); }
                else l2[size_t(i)] += b[std::abs(k)] * 0.5 * (l1[size_t(std::clamp(2 * (i + k), 0, n - 1))] + l1[size_t(std::clamp(2 * (i + k) + 1, 0, n - 1))]);
              }
            full[size_t(e)] = down ? 0.75 * l2[size_t(r / 2)] + 0.25 * l2[size_t(std::clamp(r / 2 + (r % 2 ? 1 : -1), 0, n / 2 - 1))] : l2[size_t(r)];
          }
          for (int k = 0; k < 24; ++k) {
            const int at = first + k;
            sum += w(base + r, k);
            mirror = mirror && std::abs(w(base + r, k) - w(base + rows - 1 - r, n - 1 - at - first_m)) <= 3;   // (what rounding leaves over goes to one of the two largest)
            double want = at < 0 || at >= n ? 0 : full[size_t(at)];
            if (k == 0) for (int e = 0; e < at; ++e) want += full[size_t(e)];
            if (k == 23) for (int e = at + 1; e < n; ++e) want += full[size_t(e)];
            off = std::max(off, std::fabs(w(base + r, k) - want * 65535));
          }
          sums = sums && sum == 65535;
        }
      }
      ok(sums, std::string(kPresets[p].name) + ": every row of the table adds up to one");
      ok(mirror, std::string(kPresets[p].name) + ": the table is the same from both edges");
      ok(off < 8, std::string(kPresets[p].name) + ": the table says what its steps say (" + std::to_string(off) + " of 65535 apart)");
    }
  }
  {
    DrawState st;
    st.s = 4; st.level = 70;
    const PresetDef& soft = kPresets[1];
    PassPlan p = plan_passes(st, soft, 0, true);
    ok(p.bloom && p.wide && p.u_k1 == 1.3 && p.u_k2 == 0.7 && p.u_fx == 1 && p.u_level == 70 && p.u_plane == 0, "soft s4: full bloom");
    ok(p.u_s == 4 && p.u_h == 576 && p.u_gap == gap_eff(0.24, 4) && p.u_vig == 0.25 && p.u_gain == 1, "soft s4: uniforms");
    double w1[5], w2[5];
    gauss9(soft.sig1, w1); gauss9(soft.sig2, w2);
    ok(std::equal(w1, w1 + 5, p.w1) && std::equal(w2, w2 + 5, p.w2), "blur weights: sigma 1, and sigma 2");
    p = plan_passes(st, kPresets[0], 0, true);
    ok(p.bloom && !p.wide && p.u_k1 == 1.0 && p.u_k2 == 0, "crisp never wide");
    DrawState off = st; off.fx = false;
    p = plan_passes(off, soft, 0, true);
    ok(!p.bloom && !p.wide && p.u_k1 == 0 && p.u_k2 == 0 && p.u_fx == 0, "fx off: no bloom, u_fx 0");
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
    check_change_detect();
    check_gl_passes(N);
    check_gl_cpu_halo();
    check_gl_programs();
    check_gl_present();
    check_gl_edges();
    check_gl_sources(repo);
  }

  if (g_fails) { std::fprintf(stderr, "pocket_display_test: %d of %d checks FAILED\n", g_fails, g_checks); return 1; }
  std::printf("pocket_display_test: PASS (%d checks)\n", g_checks);
  return 0;
}
