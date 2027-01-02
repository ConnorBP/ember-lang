// halo_trial_test: a chip nobody has tried finds out by itself how it draws the halo (DisplayGl::choose_halo, console/display/halo_trial.hpp). No GL: a made-up driver, the recording table of
// display_gl_recorder.hpp with compute shaders added, whose pictures, times and mishaps the test decides.
//   1. the same picture and clearly faster: the dispatch, noted; later starts read the note and compare nothing
//   2. slower, as fast, a little faster: the passes, noted; later starts build nothing. As fast, and the driver's work is less: the dispatch
//   3. a wrong halo, wrong cells, a program that is not built, a GL error: the passes, noted
//   4. the driver hangs, or the program is ended: at EVERY call the trial and the game's first 59 pictures make to the driver, one start each. The next start keeps the passes and gives the driver nothing of the dispatch, and
//      the one after it too. Once with a real process that is killed
//      A driver that hangs for good: the watch (restart_watch.hpp) starts the program again in its own place, and that start keeps the passes. Control: a trial that ends is left alone
//   5. the note cannot be read (rubbish, empty, cut off anywhere, a folder or a link in its place, not ours to read): the passes, nothing built, the file left alone
//   6. a full card, a card that cannot be written, no folder: no trial at all; with room again the trial is made. A card that stops taking writes in the middle: the next start keeps the passes
//   7. another driver, other programs: a trial of their own. A context without compute shaders: no note
//   8. the chip and driver that were measured before: compared at the first start, not at later ones, never locked out by a file
// CONTROLS: every "nothing of the dispatch is given to the driver" is counted by the same counter that sees it in a start that tries; the note of an ended trial taken away, the next start tries.
#include "display_gl_recorder.hpp"
#include "display_gl.hpp"
#include "halo_trial.hpp"
#include "../native/restart_watch.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#if defined(__unix__) || defined(__APPLE__)
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../../tools/test_tmp/tidy.h"
#endif
namespace fs = std::filesystem;
using namespace ember::display;
using Way = DisplayGl::HaloWay;
static int g_checks = 0, g_fails = 0;
static void ok(bool c, const std::string& what) { ++g_checks; if (!c) { ++g_fails; if (g_fails <= 40) std::printf("FAIL %s\n", what.c_str()); } }

#ifdef EMBER_PC_POSIX
// ---- the made-up driver ----
struct Ended {};   // thrown out of a call: the program is over, nothing of it runs any more
struct Driver {
  std::string version = "OpenGL ES 3.2 v1.r6p0-01rel0.0123456789abcdef";
  double pass_ms = 7.0 / 3, dispatch_ms = 1.0, now = 0;   // a picture by the passes is three of them: 7 ms
  double pass_cpu = 0, dispatch_cpu = 0, worked = 0;      // the part of it the drawing thread is at work
  int wrong = 0;                    // 1 the halo of the dispatch, 2 its cells
  bool builds = true, error = false;
  long end_at = -1;                 // the trial's call at which the program ends, counted from the first after the note was written
  bool kill = false;                // ... by a real SIGKILL
  bool hang = false;                // ... or not at all: the call never comes back
  std::string stop_card;            // from the first dispatch on the card takes no more bytes
  // what it was asked to do
  long calls = 0, dispatches = 0, compute_programs = 0, reads = 0;
  bool counting = false;
  std::set<unsigned> images;        // the textures a shader writes: cs_halo_ and cs_cells_
  std::set<unsigned> halos;
  unsigned attached = 0;            // the texture a framebuffer got last
};
static Driver* D = nullptr;
static void full_card(bool on) {
  static struct rlimit old; static bool have = false;
  if (!have) { ::getrlimit(RLIMIT_FSIZE, &old); ::signal(SIGXFSZ, SIG_IGN); have = true; }
  struct rlimit l = old;
  if (on) l.rlim_cur = 0;
  ::setrlimit(RLIMIT_FSIZE, &l);
}
static void call() {
  if (!D->counting) return;
  if (D->calls++ == D->end_at) { if (D->kill) ::raise(SIGKILL); while (D->hang) ::pause(); throw Ended(); }
}
static const gl::GLubyte* d_GetString(gl::GLenum n) { return (const gl::GLubyte*)(n == gl::VERSION ? D->version.c_str() : n == gl::RENDERER ? "Mali-G31" : "maker"); }
static void d_GetIntegerv(gl::GLenum p, gl::GLint* v) { if (p == gl::MAX_COMPUTE_WORK_GROUP_INVOCATIONS) *v = 128; else rec::s_GetIntegerv(p, v); }
static gl::GLuint d_CreateShader(gl::GLenum t) { call(); if (t == gl::COMPUTE_SHADER) ++D->compute_programs; return rec::s_CreateShader(t); }
static void d_LinkProgram(gl::GLuint p) { call(); rec::s_LinkProgram(p); }
static void d_GetShaderiv(gl::GLuint s, gl::GLenum p, gl::GLint* v) { rec::s_GetShaderiv(s, p, v); if (!D->builds && D->compute_programs && p == gl::COMPILE_STATUS) *v = 0; }
static void d_DrawArrays(gl::GLenum, gl::GLint, gl::GLsizei) { call(); D->now += D->pass_ms; D->worked += D->pass_cpu; }
static void d_BufferData(gl::GLenum t, gl::GLsizeiptr n, const void* d, gl::GLenum u) { call(); if (d) rec::s_BufferData(t, n, d, u); }
static void d_TexImage2D(gl::GLenum, gl::GLint, gl::GLint, gl::GLsizei, gl::GLsizei, gl::GLint, gl::GLenum, gl::GLenum, const void*) {}
static void d_TexSubImage2D(gl::GLenum, gl::GLint, gl::GLint, gl::GLint, gl::GLsizei, gl::GLsizei, gl::GLenum, gl::GLenum, const void*) { call(); }
static void d_TexStorage(gl::GLenum, gl::GLsizei, gl::GLenum f, gl::GLsizei w, gl::GLsizei) { call(); if (f == gl::RGBA8) { D->images.insert(rec::g->units[rec::g->unit]); if (w == 80) D->halos.insert(rec::g->units[rec::g->unit]); } }
static void d_FramebufferTexture2D(gl::GLenum, gl::GLenum, gl::GLenum, gl::GLuint t, gl::GLint) { D->attached = t; }
static void d_Uniform4iv(gl::GLint, gl::GLsizei, const gl::GLint*) {}
static void d_Uniform1fv(gl::GLint, gl::GLsizei, const gl::GLfloat*) {}
static void d_BindImage(gl::GLuint, gl::GLuint, gl::GLint, gl::GLboolean, gl::GLint, gl::GLenum, gl::GLenum) {}
static void d_BindBase(gl::GLenum, gl::GLuint, gl::GLuint) {}
static void d_MemBarrier(gl::GLbitfield) { call(); }
static void d_Dispatch(gl::GLuint, gl::GLuint, gl::GLuint) { call(); ++D->dispatches; D->now += D->dispatch_ms; D->worked += D->dispatch_cpu; if (!D->stop_card.empty()) full_card(true); }
static gl::GLenum d_GetError() { return D->error && D->dispatches ? 0x502 : 0; }
static void d_ReadPixels(gl::GLint, gl::GLint, gl::GLsizei w, gl::GLsizei h, gl::GLenum, gl::GLenum, void* to) {
  call();
  ++D->reads;
  uint8_t* o = (uint8_t*)to;
  for (long i = 0; i < (long)w * h * 4; ++i) o[i] = uint8_t(i * 7 + w);      // one picture, whoever drew it
  const bool image = D->images.count(D->attached) != 0, halo = D->halos.count(D->attached) != 0;
  if (image && ((D->wrong == 1 && halo) || (D->wrong == 2 && !halo))) o[w * 4 * (h / 2) + 5] ^= 16;   // one byte of it
}
static gl::Gles2 table() {
  gl::Gles2 t = rec::table();
  t.GetString = d_GetString; t.GetIntegerv = d_GetIntegerv; t.CreateShader = d_CreateShader; t.LinkProgram = d_LinkProgram; t.GetShaderiv = d_GetShaderiv; t.DrawArrays = d_DrawArrays;
  t.BufferData = d_BufferData; t.TexImage2D = d_TexImage2D; t.TexSubImage2D = d_TexSubImage2D; t.FramebufferTexture2D = d_FramebufferTexture2D; t.GetError = d_GetError; t.ReadPixels = d_ReadPixels;
  t.TexStorage = d_TexStorage; t.Uniform4iv = d_Uniform4iv; t.Uniform1fv = d_Uniform1fv; t.BindImage = d_BindImage; t.BindBase = d_BindBase; t.MemBarrier = d_MemBarrier; t.Dispatch = d_Dispatch;
  return t;
}

// One start of the program: the choice, then `pictures` of the game, then the end. `on`: the dispatch draws from now on; `ended`: it was ended in the middle.
enum End { kClean, kCut, kLostContext };   // left in good order; cut off (a flat battery) after the pictures; the context lost after them
struct Start { bool on = false, ended = false; long calls = 0, dispatches = 0, built = 0, reads = 0, all = 0; std::string why; };   // (all: with the pictures' calls)
static Start start(Driver d, const std::string& dir, Way way = Way::Try, int pictures = 1, End end = kClean) {
  rec::Rec R;
  rec::g = &R;
  D = &d;
  Start s;
  auto dg = std::make_unique<DisplayGl>();
  dg->test_halo_clock([&d](bool cpu) { return cpu ? d.worked : d.now; });
  std::string err;
  ok(dg->init(table(), err), "the made-up driver comes up: " + err);
  uint8_t pal[64];
  std::memset(pal, 200, sizeof pal);   // (colour 12 gives off light)
  dg->set_palette(pal);
  dg->set_look(kPresets[kDefaultPreset], 0);
  d.counting = true;
  d.calls = d.reads = 0;
  try { s.on = dg->choose_halo(way, dir); } catch (const Ended&) { s.ended = true; }
  if (!s.ended) ok(s.on == dg->halo_compute_on(), "choose_halo() answers what then draws");
  s.calls = d.calls; s.dispatches = d.dispatches; s.built = d.compute_programs; s.reads = d.reads; s.why = dg->halo_why();
  full_card(!d.stop_card.empty() && d.dispatches);
  for (int i = 0; i < pictures && !s.ended; ++i) {   // the pictures that follow go the way that was chosen
    std::vector<uint8_t> fb(160 * 144, uint8_t(12 + i % 2));
    DrawState st;
    const long before = d.dispatches;
    try { dg->draw(st, fb.data(), nullptr); } catch (const Ended&) { s.ended = true; break; }
    if (i < 2) ok((d.dispatches > before) == s.on, "the next picture is drawn that way");
  }
  s.all = d.calls;
  d.counting = false;
  if (!s.ended && end == kLostContext) dg->give_up_halo("lost");
  if (!s.ended && end != kCut) dg->destroy();
  full_card(false);
  rec::g = nullptr;
  D = nullptr;
  return s;
}
static std::vector<std::string> notes(const std::string& dir) {
  std::vector<std::string> v;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) v.push_back(it->path().string());
  return v;
}
static std::string text_of(const std::string& file) { std::ifstream f(file, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), {}); }
static void write(const std::string& file, const std::string& t) { std::ofstream f(file, std::ios::binary | std::ios::trunc); f << t; }

int main(int argc, char** argv) {
  if (argc == 3 && std::string(argv[1]) == "--start") {   // the program that the watch starts again (below): 0 when this start keeps the passes and gives the driver nothing of the dispatch
    const char* word = std::getenv("EMBER_HALO");
    if (!word) {   // the first time: a driver that hangs at the trial's twentieth call
      Driver s;
      s.dispatch_ms = 2; s.end_at = 20; s.hang = true;
      ember::pocket::RestartWatch watch(50, [] { ember::pocket::restart_program("test: the driver hangs"); });
      start(s, argv[2]);
      return 3;
    }
    Driver s;
    s.dispatch_ms = 2;
    const Start b = start(s, argv[2]);
    return std::string(word) == "gpu" && !b.on && b.built == 0 && b.calls == 0 && !halo_trial_wanted(word, "Mali-G31") ? 0 : 4;
  }
  const std::string root = tidy::mk("ember_htrial");
  if (root.empty()) { std::printf("no scratch folder\n"); return 1; }
  int n_dir = 0;
  auto fresh = [&]() { return root + "/d" + std::to_string(++n_dir); };
  Driver good;   // passes of 7 ms against one dispatch of 2
  good.dispatch_ms = 2.0;

  {   // 1
    const std::string d = fresh();
    const Start a = start(good, d), b = start(good, d);
    ok(a.on && a.built == 1 && a.dispatches > 2 && a.reads > 3, "fast: the first start tries the dispatch and takes it (" + a.why + ")");
    ok(notes(d).size() == 1 && text_of(notes(d)[0]).find("dispatch ") != std::string::npos, "fast: it is noted");
    ok(b.on && b.built == 1 && b.dispatches == 0 && b.reads == 0, "fast: the next start takes it without a comparison (" + b.why + ")");
    Driver worse = good; worse.wrong = 1; worse.dispatch_ms = 90;
    ok(start(worse, d).on, "fast, control: it is the note that later starts go by, not a new trial");
  }
  for (const double ms : {7.0, 6.0, 20.0}) {   // 2 (the passes take 7)
    const std::string d = fresh();
    Driver s = good; s.dispatch_ms = ms;
    const Start a = start(s, d), b = start(good, d);
    ok(!a.on && a.dispatches > 2, "a dispatch of " + std::to_string(ms) + " ms against passes of 7: the passes (" + a.why + ")");
    ok(!b.on && b.built == 0 && b.calls == 0, "and the next start gives the driver nothing of it");
  }
  {   // as long, and the driver's work is what it saves (a tile chip); and the other way round
    Driver s = good; s.dispatch_ms = 6.5; s.pass_cpu = 2; s.dispatch_cpu = 1;
    ok(start(s, fresh()).on, "a dispatch that takes as long and leaves the processor in peace is taken");
    s.pass_cpu = 0.5; s.dispatch_cpu = 6;
    ok(!start(s, fresh()).on, "one that takes as long and keeps the processor at work is not");
    s = good; s.dispatch_ms = 9; s.pass_cpu = 2.3; s.dispatch_cpu = 0;
    ok(!start(s, fresh()).on, "one that keeps everybody waiting is not, however little work it is");
  }
  using Cost = HaloTrial::Cost;
  ok(HaloTrial::cheaper(Cost{10, 0}, Cost{8, 0}) && !HaloTrial::cheaper(Cost{10, 0}, Cost{8.1, 0}) && !HaloTrial::cheaper(Cost{}, Cost{}) && !HaloTrial::cheaper(Cost{10, 5}, Cost{0, 1}) && !HaloTrial::cheaper(Cost{0, 9}, Cost{1, 0}), "clearly cheaper: four fifths at most, and a time that was measured");
  for (int k = 1; k <= 4; ++k) {   // 3
    const std::string d = fresh(), what = k == 1 ? "a wrong halo" : k == 2 ? "wrong cells" : k == 3 ? "a program that is not built" : "a GL error";
    Driver s = good;
    if (k <= 2) s.wrong = k;
    s.builds = k != 3;
    s.error = k == 4;
    const Start a = start(s, d), b = start(good, d);
    ok(!a.on && a.built == 1, what + ": the passes (" + a.why + ")");
    ok(!b.on && b.built == 0 && b.dispatches == 0, what + ": and the next start gives the driver nothing of it (" + b.why + ")");
  }
  {   // 4
    const long tried = start(good, fresh()).calls, n = start(good, fresh(), Way::Try, DisplayGl::kTrialPictures - 1).all;   // the trial's calls, then those of the game's first pictures
    ok(tried > 60 && n > tried + 100, "the trial makes many calls to the driver (" + std::to_string(n) + ")");
    long wrong = 0, lost = 0;
    for (long k = 0; k < n; ++k) {
      const std::string d = fresh();
      Driver s = good; s.end_at = k;
      const Start a = start(s, d, Way::Try, DisplayGl::kTrialPictures - 1);
      if (!a.ended) ++lost;
      for (int again = 0; again < 2; ++again) { const Start b = start(good, d); if (b.on || b.built || b.dispatches || b.calls) ++wrong; }
      if (k % 50 == 7) {   // control
        for (const std::string& f : notes(d)) fs::remove(f);
        ok(start(good, d).on, "ended, control: without the note the next start tries");
      }
    }
    ok(lost == 0, "ended at each of " + std::to_string(n) + " calls");
    ok(wrong == 0, "ended at any call: the two starts after it keep the passes and give the driver nothing of the dispatch (" + std::to_string(wrong) + " did not)");
    for (const int pictures : {0, 1, DisplayGl::kTrialPictures - 1, DisplayGl::kTrialPictures, 200})
      for (const End end : {kClean, kCut, kLostContext}) {
        const std::string e = fresh();
        const bool noted = pictures >= DisplayGl::kTrialPictures || end == kClean;
        ok(start(good, e, Way::Try, pictures, end).on && start(good, e).on == noted, "after a good trial " + std::to_string(pictures) + " pictures and " + (end == kClean ? "a clean end" : end == kCut ? "a flat battery" : "a lost context") + ": the next start " + (noted ? "takes the dispatch" : "keeps the passes"));
      }
    const std::string d = fresh();
    const pid_t pid = ::fork();
    if (pid == 0) { Driver s = good; s.end_at = tried / 2; s.kill = true; start(s, d); ::_exit(0); }
    int st = 0;
    ::waitpid(pid, &st, 0);
    ok(WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL, "a process killed in its trial");
    const Start b = start(good, d);
    ok(!b.on && b.built == 0 && b.why.find("did not come to its end") != std::string::npos, "the next process keeps the passes (" + b.why + ")");
  }
  {   // the watch
    const std::string d = fresh();
    const pid_t pid = ::fork();
    if (pid == 0) { ::unsetenv("EMBER_HALO"); ::execl("/proc/self/exe", argv[0], "--start", d.c_str(), (char*)nullptr); ::_exit(9); }
    int st = 0;
    ::waitpid(pid, &st, 0);
#if defined(__linux__)
    ok(WIFEXITED(st) && WEXITSTATUS(st) == 0, "a driver that hangs for good: the program is started again and keeps the passes (" + std::to_string(WIFEXITED(st) ? WEXITSTATUS(st) : -1) + ")");
#endif
    bool acted = false;
    Start a;
    { ember::pocket::RestartWatch watch(600000, [&] { acted = true; }); a = start(good, fresh()); }
    ok(a.on && !acted, "the watch, control: a trial that ends is left alone");
  }
  {   // 5
    const std::string d = fresh();
    start(good, d);
    const std::string file = notes(d).at(0), whole = text_of(file);
    ok(whole.size() == HaloTrial::kBytes && start(good, d).on, "unreadable, control: the whole note is taken");
    std::vector<std::pair<std::string, std::string>> bad = {{"empty", ""}, {"rubbish", std::string(HaloTrial::kBytes, 'x')}, {"zeros", std::string(HaloTrial::kBytes, '\0')}, {"longer", whole + " "}, {"another word", whole}};
    bad.back().second.replace(9, 8, "dispatcH");
    for (size_t k = 1; k < whole.size(); k += 13) bad.push_back({"cut after " + std::to_string(k), whole.substr(0, k)});
    for (const auto& b : bad) {
      write(file, b.second);
      const Start s = start(good, d);
      ok(!s.on && s.built == 0 && text_of(file) == b.second, "a note that is " + b.first + ": the passes, nothing built, the file as it was (" + s.why + ")");
    }
    fs::remove(file);
    fs::create_directory(file);
    { const Start s = start(good, d); ok(!s.on && s.built == 0, "a folder in the note's place: the passes"); }
    fs::remove(file);
    write(root + "/elsewhere", whole);
    ok(::symlink((root + "/elsewhere").c_str(), file.c_str()) == 0, "a link is planted");
    { const Start s = start(good, d); ok(!s.on && s.built == 0 && text_of(root + "/elsewhere") == whole, "a link in the note's place: the passes"); }
    fs::remove(file);
    if (::geteuid() != 0) {
      write(file, whole);
      ::chmod(file.c_str(), 0);
      { const Start s = start(good, d); ok(!s.on && s.built == 0, "a note nobody may read: the passes"); }
      ::chmod(file.c_str(), 0600);
      ok(start(good, d).on, "and with the right to read it, it counts");
    }
  }
  {   // 6
    const std::string d = fresh();
    fs::create_directory(d);
    full_card(true);
    const Start a = start(good, d);   // (start() gives the card its room back at the end)
    ok(!a.on && a.built == 0 && a.dispatches == 0 && notes(d).empty(), "a full card: no trial, and no file is left (" + a.why + ")");
    ok(start(good, d).on, "with room again the trial is made");
    const std::string e = fresh();
    Driver s = good; s.stop_card = e;
    const Start b = start(s, e), c = start(good, e);
    ok(b.on && !c.on && c.built == 0, "a card that takes no more in the middle of the trial: its answer holds for this start, and the next keeps the passes (" + c.why + ")");
    write(root + "/file", "x");
    const Start f = start(good, root + "/file/under"), g = start(good, "");
    ok(!f.on && f.built == 0 && !g.on && g.built == 0, "no folder can be made, or none is given: no trial");
    if (::geteuid() != 0) {
      const std::string r = fresh();
      fs::create_directory(r);
      ::chmod(r.c_str(), 0500);
      const Start h = start(good, r);
      ok(!h.on && h.built == 0, "a card that cannot be written: no trial (" + h.why + ")");
      ::chmod(r.c_str(), 0700);
      ok(start(good, r).on, "once it can, the trial is made");
      ::chmod(r.c_str(), 0500);
      ok(start(good, r).on, "and its note is read there too");
      ::chmod(r.c_str(), 0700);
    }
  }
  {   // 7
    const std::string d = fresh();
    Driver slow = good; slow.dispatch_ms = 30;
    ok(!start(slow, d).on, "another driver: the first one is slow");
    Driver other = good; other.version = "OpenGL ES 3.2 v1.r20p0-01rel0.0123456789abcdef";
    ok(start(other, d).on && notes(d).size() == 2 && !start(good, d).on, "another driver has a trial and a note of its own");
    ok(HaloTrial(d, "drv", "text a").file() != HaloTrial(d, "drv", "text b").file() && HaloTrial(d, "drv", "text a").file() == HaloTrial(d, "drv", "text a").file(), "other programs have a note of their own");
    const std::string e = fresh();
    for (const char* v : {"OpenGL ES 2.0 x", "OpenGL ES 3.0 x"}) { Driver o = good; o.version = v; const Start s = start(o, e); ok(!s.on && s.built == 0 && notes(e).empty(), std::string("no compute shaders, no note: ") + v); }
  }
  {   // 8
    const std::string d = fresh();
    Driver slow = good; slow.dispatch_ms = 30;   // (the known chip is not timed)
    const Start a = start(slow, d, Way::Known), b = start(slow, d, Way::Known);
    ok(a.on && a.reads == 4 && b.on && b.reads == 0, "a known chip: compared at the first start, not at the next (" + a.why + "; " + b.why + ")");
    write(notes(d).at(0), "rubbish");
    { const Start s = start(slow, d, Way::Known); ok(s.on && s.reads == 4, "a known chip with a note that cannot be read: compared again"); }
    ok(start(slow, d, Way::Known).reads == 0, "and noted again");
    const std::string e = fresh();
    Driver bad = good; bad.wrong = 1;
    ok(!start(bad, e, Way::Known).on && !start(good, e, Way::Known).on, "a known chip that draws it wrong: the passes, and noted");
    const std::string f = fresh();
    fs::create_directory(f);
    full_card(true);
    ok(start(good, f, Way::Known).on && notes(f).empty() && start(good, "", Way::Known).on, "a known chip with a full card or without a folder: compared, and used");
    ok(!start(good, f, Way::Passes).on, "the passes when they are asked for");
  }
  // who is tried (the host's question)
  ok(halo_trial_wanted(nullptr, "Mali-G31") && halo_trial_wanted("", "Adreno (TM) 630") && halo_trial_wanted(nullptr, "AMD Radeon Graphics"), "a chip is tried when no word was given");
  for (const char* r : {"llvmpipe (LLVM 15.0.6, 256 bits)", "softpipe", "Google SwiftShader"}) ok(!halo_trial_wanted(nullptr, r), std::string("the processor that draws is not: ") + r);
  for (const char* w : {"gpu", "cpu", "compute", "passes"}) ok(!halo_trial_wanted(w, "Mali-G31"), std::string("no trial when another word was given: ") + w);
  ok(halo_trial_wanted("try", "llvmpipe") && !halo_compute_wanted("try", "Mali-G31", "OpenGL ES 3.2 v1.r13p0-01rel0.0"), "EMBER_HALO=try asks for a trial anywhere, also on the known chip");

  std::printf("%d checks, %d failed\n", g_checks, g_fails);
  std::printf(g_fails ? "halo_trial_test: FAIL\n" : "halo_trial_test: PASS\n");
  return tidy::done(g_fails ? 1 : 0);
}
#else
int main() { std::printf("halo_trial_test: needs a POSIX system\nhalo_trial_test: PASS\n"); return 0; }
#endif
