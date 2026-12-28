// shader_pace_test: the run time limit's state machine and the guard files (plan_GPU_SHADERS 10.1), no GL.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "shader_pace.hpp"

using namespace ember::display;
static int g_checks = 0, g_fails = 0;
static void ok(bool c, const char* what) { ++g_checks; if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what); } }

int main() {
  // new -> good after 60 pictures under 40 ms
  {
    ShaderPace p;
    p.start(false, false);
    ok(p.state() == ShaderPace::kNew && p.needs_marker() && p.bands(), "a start without a record is new, with a marker and bands");
    double t = 0;
    for (int i = 0; i < 59; ++i) p.picture(3.0, t += 16.7);
    ok(p.state() == ShaderPace::kNew && !p.take_made_good(), "59 good pictures are not enough");
    p.picture(3.0, t += 16.7);
    ok(p.state() == ShaderPace::kGood && p.take_made_good() && !p.needs_marker(), "the 60th makes it good and the marker goes");
    ok(!p.take_made_good(), "made good is told once");
    ok(p.level() == 0 && p.pixel_w() == 1 && p.pixel_h() == 1 && !p.skip_picture(), "a good shader keeps its pixels and every picture");
  }
  // a known good key starts good; a slow picture alone does nothing, 6 in a row move one step; steps up after 5 s with room
  {
    ShaderPace p;
    p.start(true, false);
    ok(p.state() == ShaderPace::kGood && !p.needs_marker(), "a known key starts good, no marker");
    double t = 0;
    for (int i = 0; i < 5; ++i) p.picture(50.0, t += 50);
    p.picture(10.0, t += 16);
    for (int i = 0; i < 5; ++i) p.picture(50.0, t += 50);
    ok(p.level() == 0, "slow pictures that do not follow each other 6 times move nothing");
    for (int i = 0; i < 6; ++i) p.picture(50.0, t += 50);
    ok(p.level() == 1 && p.state() == ShaderPace::kSlow && p.pixel_w() == 1 && p.pixel_h() == 2, "6 slow in a row: pixels 1 x 2");
    for (int i = 0; i < 6; ++i) p.picture(50.0, t += 50);
    ok(p.level() == 2 && p.pixel_w() == 2 && p.pixel_h() == 2, "6 more: pixels 2 x 2");
    for (int i = 0; i < 6; ++i) p.picture(50.0, t += 50);
    ok(p.level() == 3, "6 more: every other picture");
    int drawn = 0;
    for (int i = 0; i < 10; ++i) if (!p.skip_picture()) ++drawn;
    ok(drawn == 5, "at level 3 every other picture is drawn");
    for (int i = 0; i < 6; ++i) p.picture(50.0, t += 50);
    ok(p.level() == 3, "never past the last step");
    // room: pictures well under the limit for 5 s
    for (int i = 0; i < 100; ++i) p.picture(5.0, t += 16.7);
    ok(p.level() == 3, "100 fast pictures (1.7 s) are not 5 s");
    for (int i = 0; i < 400; ++i) p.picture(5.0, t += 16.7);
    ok(p.level() == 2, "5 s with room: one step up");
  }
  // bad: one picture over 1 s goes to 2 x 2 at once, the second time off
  {
    ShaderPace p;
    p.start(false, false);
    p.picture(1200.0, 100);
    ok(p.state() == ShaderPace::kBad && p.level() == 2 && !p.off() && p.bands(), "one picture over 1 s: 2 x 2 at once, bands");
    p.picture(1500.0, 2000);
    ok(p.off(), "a second one: off for this run");
  }
  // the way back to every picture: the native host's limits (no coarser pixels: a step goes straight to every other picture)
  {
    ShaderPace::Limits l; l.coarse = false;
    ShaderPace p(l);
    p.start(false, false);
    double t = 100;
    p.picture(1200.0, t);
    ok(p.level() == 3 && p.needs_marker(), "one bad picture: every other picture");
    for (int i = 0; i < 148; ++i) p.picture(33.0, t += 33.0);
    ok(p.level() == 3, "4.9 s of pictures of 33 ms are not 5 s");
    for (int i = 0; i < 6; ++i) p.picture(33.0, t += 33.0);
    ok(p.level() == 0 && !p.off(), "5 s of pictures that are not slow (33 ms, over half the limit): every picture again");
    for (int i = 0; i < 60; ++i) p.picture(33.0, t += 33.0);
    ok(p.state() == ShaderPace::kGood && p.take_made_good() && !p.needs_marker(), "60 good pictures after it: good, the marker goes");
    p.picture(1200.0, t += 1200.0);
    ok(p.off(), "a second bad one turns it off all the same");
  }
  // a chip at the limit: 42 ms with every picture, 38 with every other one. The steps up get rarer, and none is lost for good
  {
    ShaderPace::Limits l; l.coarse = false;
    ShaderPace p(l);
    p.start(true, false);
    double t = 0, last_up = 0, gap = 0;
    int ups = 0;
    for (int i = 0; i < 6000; ++i) { const int before = p.level(); p.picture(before == 3 ? 38.0 : 42.0, t += 42.0); if (before == 3 && p.level() == 0) { ++ups; gap = t - last_up; last_up = t; } }
    ok(ups >= 5 && ups <= 12, "a step up that does not hold makes the next one wait longer");
    ok(gap > 39000.0 && gap < 42000.0, "but never more than 40 s");
    for (int i = 0; i < 1500; ++i) p.picture(20.0, t += 20.0);
    ok(p.level() == 0, "and with room it stays up");
  }
  // control: with the limit off (huge) the same hostile picture changes nothing
  {
    ShaderPace::Limits l;
    l.bad_ms = 1e12; l.slow_ms = 1e12;
    ShaderPace p(l);
    p.start(false, false);
    p.picture(5000.0, 10); p.picture(5000.0, 20);
    ok(!p.off() && p.level() == 0, "control: without a limit nothing is done");
  }
  // locked, and two lost contexts
  {
    ShaderPace p;
    p.start(true, true);
    ok(p.off() && p.state() == ShaderPace::kLocked, "a locked key is off");
    ShaderPace q;
    q.start(true, false);
    q.context_lost();
    ok(!q.off(), "one lost context does not lock");
    q.context_lost();
    ok(q.off() && q.state() == ShaderPace::kLocked, "two lost contexts lock");
  }
  // the guard: marker left behind, then quarantine, good record, try again
  {
    char tmpl[] = "/tmp/ember_pace_XXXXXX";
    if (!mkdtemp(tmpl)) { std::fprintf(stderr, "no scratch folder\n"); return 1; }
    const std::string dir = tmpl;
    {
      ShaderGuard g;
      g.init(dir);
      ok(g.stale_key().empty() && !g.locked("A"), "a fresh folder has no stale marker");
      g.arm("A");
      ok(std::filesystem::exists(g.booting_path()), "armed: the marker is there");
      g.record_good("B");
      ok(!std::filesystem::exists(g.booting_path()) && g.known_good("B"), "good: marker away, record kept");
      g.arm("A");   // the run stops here (no disarm)
    }
    {
      ShaderGuard g;
      g.init(dir);
      ok(g.stale_key() == "A" && g.locked("A") && !g.locked("B") && !std::filesystem::exists(g.booting_path()), "the next start finds the marker: A is locked, B is not");
      ok(g.known_good("B"), "the record of B stays");
      g.try_again("A");
      ok(!g.locked("A"), "TRY AGAIN lifts the lock");
      g.arm("C"); g.disarm();
      ok(!g.locked("C"), "a clean disarm leaves nothing");
    }
    // one stop is forgiven after one run without graphics; a second stop of the same key locks it for good
    {
      ShaderGuard g;
      g.init(dir);
      g.arm("D");   // the run stops here
    }
    {
      ShaderGuard g;
      g.init(dir);
      ok(g.locked("D") && !g.armed(), "D stopped the machine once: this run is drawn without its graphics");
    }
    {
      ShaderGuard g;
      g.init(dir);
      ok(!g.locked("D"), "the start after that tries D again");
      g.arm("D");   // and it stops the machine again
      ok(g.armed(), "armed is seen");
    }
    for (int i = 0; i < 2; ++i) {
      ShaderGuard g;
      g.init(dir);
      ok(g.locked("D"), i ? "and stays locked at the start after" : "a second stop locks D");
    }
    for (auto& e : std::filesystem::directory_iterator(dir)) std::filesystem::remove(e.path());
    std::filesystem::remove(dir);
  }
  std::printf("shader_pace_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
