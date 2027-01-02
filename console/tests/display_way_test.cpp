// display_way_test: how a start finds its way to draw, and what the next one learns from it (console/display/display_way.hpp, DisplayGl::find_way). No GL: a made-up driver, the recording table of
// display_gl_recorder.hpp with compute shaders added, whose pictures, times and mishaps the test decides. A start is the whole of one: the programs, the pictures (drawn, presented, swapped), the
// end; the watch is made up too (it notes and starts again at once what hangs), and real once, in a process of its own.
//   THE RULE that is held here: whatever hangs or fails costs the player one start, never two, and no file has to be deleted.
//   1. a healthy driver: the three passes held against the seven, the dispatch against the three, the clocks; the later starts draw only. Slow, near to equal: the three passes
//   2. wrong pictures, refused programs, GL errors: the next surer way in the same start
//   3. a hang at EVERY call of a start that stands on each rung of the ladder, seen by the watch and not seen by anybody, in the first, the second and the third start of a row: the
//      next start shows pictures, one rung lower at the most
//   4. a thing of the driver that ALWAYS hangs (each program's build and draw, the dispatch, the swap; the first time, the second, the 30th, the 200th): five starts in a row
//   5. a start that the player ends early; a start without any light; a clean end before a picture: what counts as good
//   6. a lost context, from every rung and at every age; a hang while the new one comes up
//   7. a crash inside a step, outside of one, in another thread; a process that is killed
//   8. the note: unreadable in every way, a full card, a card that cannot be written, another driver, another device, other programs
//   9. the chip and driver that are known: compared once, nothing else written, nothing taken back
//  10. the real watch: a driver that hangs for good starts the program again in its own place, with nothing of the old one open; one that is only slow is left alone
#include "display_gl.hpp"
#include "display_gl_recorder.hpp"
#include "../native/driver_watch.hpp"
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
static int g_checks = 0, g_fails = 0;
static void ok(bool c, const std::string& what) { ++g_checks; if (!c) { ++g_fails; if (g_fails <= 40) std::printf("FAIL %s\n", what.c_str()); } }

#ifdef EMBER_PC_POSIX
// ---- the made-up driver ----
struct Ended {};   // thrown out of a call: nothing of the program runs any more
struct Driver {
  std::string version = "OpenGL ES 3.2 v1.r6p0-01rel0.0123456789abcdef";
  double pass_ms = 7.0 / 3, dispatch_ms = 2.0, now = 0;   // a picture by the three passes: 7 ms
  double pass_cpu = 0, dispatch_cpu = 0, worked = 0;      // the part of it the drawing thread is at work
  int wrong = 0;                    // 1 the halo of the dispatch, 2 its cells, 3 the halo of the three passes
  bool error = false;               // a GL error after the first dispatch
  std::set<std::string> refuses;    // the programs it does not build (a role of the recorder, "dispatch")
  // where it stops
  long hang_at = -1;                // at this call, counted from the start of the program
  std::string hang_on; long nth = 1;   // ... or at every start the nth time it meets this thing ("build first", "draw win", "dispatch", "swap", ...)
  enum Stop { kHang, kKill, kCrash, kPause } stop = kHang;
  bool watched = true;              // the watch is there and sees it
  std::string stop_card;            // from the first dispatch on the card takes no more bytes
  // what it was asked to do
  long calls = 0, dispatches = 0, reads = 0, met = 0, skip = 0;
  std::map<std::string, long> built;
  std::vector<std::string> things;  // every call, by its thing
  std::set<unsigned> images, halos; // the textures a shader writes
  std::map<unsigned, unsigned> of;  // framebuffer -> its texture
  std::string last;                 // the role that was drawn last
  DisplayGl* dg = nullptr;          // (for the watch)
  bool marked = false; Way next = Way::Flat;
};
static Driver* D = nullptr;
static void full_card(bool on) {
  static struct rlimit old; static bool have = false;
  if (!have) { ::getrlimit(RLIMIT_FSIZE, &old); ::signal(SIGXFSZ, SIG_IGN); have = true; }
  struct rlimit l = old;
  if (on) l.rlim_cur = 0;
  ::setrlimit(RLIMIT_FSIZE, &l);
}
static void call(const std::string& thing) {
  D->things.push_back(thing);
  const bool here = D->calls++ == D->hang_at || (!D->hang_on.empty() && thing == D->hang_on && ++D->met == D->nth);
  if (!here) return;
  if (D->stop == Driver::kKill) ::raise(SIGKILL);
  if (D->stop == Driver::kCrash) ::raise(SIGSEGV);
  while (D->stop == Driver::kPause) ::pause();
  if (D->watched) { D->marked = D->dg->keeper().hung(thing.c_str(), [] { return true; }, D->next); }
  throw Ended();
}
static std::string role_of_shader(unsigned s) {   // the recorder's roles, by the text
  const std::string& t = rec::g->shader_src[s];
  if (t.find("local_size_x") != std::string::npos) return "dispatch";
  namespace G = glsl; namespace O = glsl_seven;
  const std::pair<const char*, const char*> roles[] = {{O::kFS_CELLS, "cells"}, {O::kFS_EMIT, "emission"}, {O::kFS_BLUR, "blur"}, {O::kFS_HALO, "halo"}, {G::kFS_FIRST, "first"}, {G::kFS_ACROSS, "across"}, {G::kFS_DOWN, "down"}, {G::kFS_WIN, "win"}, {G::kFS_FLAT, "flat"}};
  for (const auto& r : roles) if (t == r.first) return r.second;
  return t.find("gl_Position") != std::string::npos ? "vertex" : "blit";
}
static const gl::GLubyte* d_GetString(gl::GLenum n) { return (const gl::GLubyte*)(n == gl::VERSION ? D->version.c_str() : n == gl::RENDERER ? "Mali-G31" : "maker"); }
static void d_GetIntegerv(gl::GLenum p, gl::GLint* v) { if (p == gl::MAX_COMPUTE_WORK_GROUP_INVOCATIONS) *v = 128; else rec::s_GetIntegerv(p, v); }
static void d_CompileShader(gl::GLuint s) { const std::string r = role_of_shader(s); ++D->built[r]; call("build " + r); }
static void d_GetShaderiv(gl::GLuint s, gl::GLenum p, gl::GLint* v) { rec::s_GetShaderiv(s, p, v); if (p == gl::COMPILE_STATUS && D->refuses.count(role_of_shader(s))) *v = 0; }
static void d_LinkProgram(gl::GLuint p) { rec::s_LinkProgram(p); call("link " + rec::g->prog[p].role); }
static void d_DrawArrays(gl::GLenum, gl::GLint, gl::GLsizei) { D->last = rec::g->prog[rec::g->cur_prog].role; call("draw " + D->last); D->now += D->pass_ms; D->worked += D->pass_cpu; }
static void d_BufferData(gl::GLenum t, gl::GLsizeiptr n, const void* d, gl::GLenum u) { call("buffer"); if (d) rec::s_BufferData(t, n, d, u); }
static void d_TexImage2D(gl::GLenum, gl::GLint, gl::GLint, gl::GLsizei, gl::GLsizei, gl::GLint, gl::GLenum, gl::GLenum, const void*) { call("texture"); }
static void d_TexSubImage2D(gl::GLenum, gl::GLint, gl::GLint, gl::GLint, gl::GLsizei, gl::GLsizei, gl::GLenum, gl::GLenum, const void*) { call("send"); }
static void d_TexStorage(gl::GLenum, gl::GLsizei, gl::GLenum f, gl::GLsizei w, gl::GLsizei) { call("image"); if (f == gl::RGBA8) { D->images.insert(rec::g->units[rec::g->unit]); if (w == 80) D->halos.insert(rec::g->units[rec::g->unit]); } }
static void d_FramebufferTexture2D(gl::GLenum, gl::GLenum, gl::GLenum, gl::GLuint t, gl::GLint) { D->of[rec::g->fbo] = t; }
static void d_Uniform4iv(gl::GLint, gl::GLsizei, const gl::GLint*) {}
static void d_Uniform1fv(gl::GLint, gl::GLsizei, const gl::GLfloat*) {}
static void d_BindImage(gl::GLuint, gl::GLuint, gl::GLint, gl::GLboolean, gl::GLint, gl::GLenum, gl::GLenum) {}
static void d_BindBase(gl::GLenum, gl::GLuint, gl::GLuint) {}
static void d_MemBarrier(gl::GLbitfield) { call("barrier"); }
static void d_Dispatch(gl::GLuint, gl::GLuint, gl::GLuint) { call("dispatch"); D->last = "dispatch"; ++D->dispatches; D->now += D->dispatch_ms; D->worked += D->dispatch_cpu; if (!D->stop_card.empty()) full_card(true); }
static gl::GLenum d_GetError() { return D->error && D->dispatches ? 0x502 : 0; }
static void d_ReadPixels(gl::GLint, gl::GLint, gl::GLsizei w, gl::GLsizei h, gl::GLenum, gl::GLenum, void* to) {
  call("read after " + D->last);
  ++D->reads;
  uint8_t* o = (uint8_t*)to;
  for (long i = 0; i < (long)w * h * 4; ++i) o[i] = uint8_t(i * 7 + w);      // one picture, whoever drew it
  const unsigned t = D->of[rec::g->fbo];
  const bool image = D->images.count(t) != 0, halo = D->halos.count(t) != 0;
  if ((image && ((D->wrong == 1 && halo) || (D->wrong == 2 && !halo))) || (D->wrong == 3 && D->last == "down" && w == 80)) o[w * 4 * (h / 2) + 5] ^= 16;   // one byte of it
}
static gl::Gles2 table() {
  gl::Gles2 t = rec::table();
  t.GetString = d_GetString; t.GetIntegerv = d_GetIntegerv; t.CompileShader = d_CompileShader; t.LinkProgram = d_LinkProgram; t.GetShaderiv = d_GetShaderiv; t.DrawArrays = d_DrawArrays;
  t.BufferData = d_BufferData; t.TexImage2D = d_TexImage2D; t.TexSubImage2D = d_TexSubImage2D; t.FramebufferTexture2D = d_FramebufferTexture2D; t.GetError = d_GetError; t.ReadPixels = d_ReadPixels;
  t.TexStorage = d_TexStorage; t.Uniform4iv = d_Uniform4iv; t.Uniform1fv = d_Uniform1fv; t.BindImage = d_BindImage; t.BindBase = d_BindBase; t.MemBarrier = d_MemBarrier; t.Dispatch = d_Dispatch;
  return t;
}

// ---- one start of the program ----
enum End { kClean, kSwitch };                 // left in good order; the power switch
struct Plan {
  int pictures = 70;                          // of the game, with a halo from picture `dark` on
  int dark = 1;                               // (a first picture without any light: a fade)
  End end = kClean;
  int lose_at = -1;                           // the context is lost after this many pictures
  long hang_in_new = -1;                      // ... and the driver stops at this call of the new one
  WayWish::Mode mode = WayWish::Learn;
  std::string device = "this one";
};
struct Start {
  Way way = Way::Flat;                        // what draws at the end of it
  bool ended = false;                         // it hung (or was ended) in the middle, and that was the end of it
  bool hung = false;                          // it hung, and perhaps the watch started it again
  bool restarts = false;                      // and the watch starts the program again
  int shown = 0;                              // the pictures that came to the screen (a flat start: all of them)
  long calls = 0, calls_init = 0, dispatches = 0, reads = 0, skipped = 0;
  std::map<std::string, long> built;
  std::vector<std::string> things;
  std::string why;
};
static Start run(Driver& d, const std::string& dir, const Plan& p, Way most) {
  rec::Rec R;
  R.keep_log = false;
  rec::g = &R;
  D = &d;
  Start s;
  auto dg = std::make_unique<DisplayGl>();
  d.dg = dg.get();
  d.calls = d.met = d.reads = d.dispatches = 0;
  d.marked = false;
  d.built.clear(); d.things.clear(); d.images.clear(); d.halos.clear(); d.of.clear();
  dg->test_halo_clock([&d](bool cpu) { return cpu ? d.worked : d.now; });
  WayWish w;
  w.mode = p.mode; w.most = most; w.dir = dir; w.device = p.device;
  dg->set_way(w);
  uint8_t pal[64];
  std::memset(pal, 200, sizeof pal);          // (colour 12 gives off light, colour 1 none)
  dg->set_palette(pal);
  dg->set_look(kPresets[kDefaultPreset], 0);
  std::string err;
  bool up = false;
  try { up = dg->init(table(), err); } catch (const Ended&) { s.ended = true; }
  s.calls_init = d.calls;
  s.dispatches = d.dispatches; s.reads = d.reads; s.built = d.built;
  for (int i = 0; i < p.pictures && !s.ended; ++i) {
    if (!up) { ++s.shown; continue; }         // the flat picture, by SDL
    std::vector<uint8_t> fb(160 * 144, uint8_t(i < p.dark ? 1 : 12 + i % 2));
    DrawState st;
    st.s = 4;
    try {
      const long before = d.dispatches;
      dg->draw(st, fb.data(), nullptr);
      if (i > p.dark) ok((d.dispatches > before) == (dg->way() == Way::Dispatch), "a picture with a halo is drawn by the way that is told");
      dg->present(0, 720, 720, 40, 72, 640, 576, true);
      call("swap");
      dg->shown();
      ++s.shown;
      if (i + 1 == p.lose_at) {
        dg->context_lost();
        R = rec::Rec();
        R.keep_log = false;
        d.images.clear(); d.halos.clear(); d.of.clear(); d.reads = d.dispatches = 0; d.built.clear();
        if (p.hang_in_new >= 0) d.hang_at = d.calls + p.hang_in_new;
        up = dg->init(table(), err);
        s.dispatches = d.dispatches; s.reads = d.reads; s.built = d.built;
      }
    } catch (const Ended&) { s.ended = true; }
  }
  s.way = up ? dg->way() : Way::Flat;
  s.why = up ? dg->way_why() : err;
  s.calls = d.calls;
  s.things = d.things;
  s.restarts = s.ended && d.marked && !dg->keeper().any_shown();
  if (!s.ended && p.end == kClean) dg->destroy();
  full_card(false);
  rec::g = nullptr;
  D = nullptr;
  return s;
}
// What the player lives through when he switches on once: the program, and the program again as often as the watch starts it.
static Start start(Driver d, const std::string& dir, Plan p = Plan()) {
  Way most = Way::Dispatch;
  bool hung = false;
  for (int again = 0;; ++again) {
    Start s = run(d, dir, p, most);
    s.hung = hung = hung || s.ended;
    if (!s.restarts) return s;
    ok(again < 4 && int(d.next) < 3, "a start ends somewhere");
    if (again >= 4) return s;
    most = d.next;
    d.hang_at = -1;
  }
}
static std::vector<std::string> notes(const std::string& dir) {
  std::vector<std::string> v;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) v.push_back(it->path().string());
  return v;
}
static std::string text_of(const std::string& file) { std::ifstream f(file, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), {}); }
static void write(const std::string& file, const std::string& t) { std::ofstream f(file, std::ios::binary | std::ios::trunc); f << t; }
static WayNote note_in(const std::string& dir) { WayNote n; const auto v = notes(dir); if (v.size() != 1 || !WayNote::parse(text_of(v[0]), n)) n.way = Way::Flat, n.why = "no note"; return n; }
static std::string name(Way w) { return way_name(w); }
static void on_crash(int sig) { WayKeeper::crashed(); ::signal(sig, SIG_DFL); ::raise(sig); }

int main(int argc, char** argv) {
  if (argc == 4 && std::string(argv[1]) == "--start") {   // the program that the watch starts again: `argv[3]` says what hangs
    const char* most = std::getenv("EMBER_HALO_MOST");
    Driver d;
    d.hang_on = argv[3]; d.stop = Driver::kPause;
    if (!most) {
      ::alarm(120);   // (it outlives the restarts: a program that started itself for ever would hold up the test)
      const int open_on_purpose = ::open("/dev/null", O_RDONLY);   // (what the first program had open: the screen, the pads)
      ::setenv("WAY_TEST_FD", std::to_string(open_on_purpose).c_str(), 1);
    } else {
      const int fd = std::atoi(std::getenv("WAY_TEST_FD"));
      if (fd < 3 || ::fcntl(fd, F_GETFD) != -1) return 5;           // it is open still
    }
    ember::pocket::ProgramRestart again;
    std::unique_ptr<DisplayGl> dg;
    rec::Rec R;
    rec::g = &R; D = &d;
    dg = std::make_unique<DisplayGl>();
    d.dg = dg.get();
    dg->test_halo_clock([&d](bool cpu) { return cpu ? d.worked : d.now; });
    ember::pocket::DriverWatch watch(60, [&](const char* what, const ember::pocket::DriverWatch::Still& still) {
      Way next = Way::Flat;
      if (dg->keeper().hung(what, still, next) && !dg->keeper().any_shown()) again.go(what, next);
    }, [&] { dg->keeper().came_back(); });
    dg->set_step([&](const char* what) { watch.step(what); });
    WayWish w = way_wish("try", most, "Mali-G31", d.version);
    w.dir = argv[2];
    dg->set_way(w);
    std::string err;
    const bool up = dg->init(table(), err);
    return 10 + int(up ? dg->way() : Way::Flat);
  }
  WayKeeper::test_no_sync() = true;
  const std::string root = tidy::mk("ember_way");
  if (root.empty()) { std::printf("no scratch folder\n"); return 1; }
  int n_dir = 0;
  auto fresh = [&]() { return root + "/d" + std::to_string(++n_dir); };
  const Driver good;
  // A card on which the starts before have left a note.
  auto card = [&](const WayNote& n) {
    const std::string d = fresh();
    start(good, d);
    write(notes(d).at(0), n.text());
    return d;
  };
  auto note = [](Way w, bool is_good, WayNote::At at = WayNote::Done, int n = 0) { WayNote k; k.way = w; k.good = is_good; k.held = true; k.at = at; k.n = n; k.why = "made by the test"; return k; };

  {   // 1
    const std::string d = fresh();
    const Start a = start(good, d), b = start(good, d);
    ok(a.way == Way::Dispatch && a.reads > 20 && a.built.at("first") == 1 && a.built.at("cells") == 1 && a.built.at("dispatch") == 1, "healthy: the first start holds the three against the seven, the dispatch against the three, and takes it (" + a.why + ")");
    ok(note_in(d).way == Way::Dispatch && note_in(d).good && note_in(d).at == WayNote::Done, "healthy: after 60 pictures it is noted as good");
    ok(b.way == Way::Dispatch && b.reads == 0 && b.dispatches == 0 && b.built.count("cells") == 0, "healthy: the next start builds and compares nothing but its own way (" + b.why + ")");
    Driver worse = good; worse.wrong = 1; worse.dispatch_ms = 90;
    ok(start(worse, d).way == Way::Dispatch, "healthy, control: it is the note that later starts go by, not a new trial");
  }
  for (const double ms : {7.0, 6.0, 20.0}) {   // (the three passes take 7)
    const std::string d = fresh();
    Driver s = good; s.dispatch_ms = ms;
    const Start a = start(s, d), b = start(good, d);
    ok(a.way == Way::Three, "a dispatch of " + std::to_string(ms) + " ms against passes of 7: the passes (" + a.why + ")");
    ok(b.way == Way::Three && b.built.count("dispatch") == 0 && b.reads == 0 && note_in(d).good, "and the next start gives the driver nothing of it");
  }
  {
    Driver s = good; s.dispatch_ms = 6.5; s.pass_cpu = 2; s.dispatch_cpu = 1;
    ok(start(s, fresh()).way == Way::Dispatch, "a dispatch that takes as long and leaves the processor in peace is taken");
    s.pass_cpu = 0.5; s.dispatch_cpu = 6;
    ok(start(s, fresh()).way == Way::Three, "one that takes as long and keeps the processor at work is not");
    s = good; s.dispatch_ms = 9; s.pass_cpu = 2.3; s.dispatch_cpu = 0;
    ok(start(s, fresh()).way == Way::Three, "one that keeps everybody waiting is not, however little work it is");
  }
  ok(clearly_cheaper({10, 0}, {8, 0}) && !clearly_cheaper({10, 0}, {8.1, 0}) && !clearly_cheaper({}, {}) && !clearly_cheaper({10, 5}, {0, 1}) && !clearly_cheaper({0, 9}, {1, 0}), "clearly cheaper: four fifths at most, and a time that was measured");

  {   // 2
    struct Case { const char* what; std::function<void(Driver&)> set; Way way; };
    const Case cases[] = {
        {"a wrong halo of the dispatch", [](Driver& d) { d.wrong = 1; }, Way::Three},
        {"wrong cells of the dispatch", [](Driver& d) { d.wrong = 2; }, Way::Three},
        {"a dispatch that is not built", [](Driver& d) { d.refuses = {"dispatch"}; }, Way::Three},
        {"a GL error after the dispatch", [](Driver& d) { d.error = true; }, Way::Three},
        {"a wrong halo of the three passes", [](Driver& d) { d.wrong = 3; }, Way::Seven},
        {"the three: first is not built", [](Driver& d) { d.refuses = {"first"}; }, Way::Seven},
        {"the three: across is not built", [](Driver& d) { d.refuses = {"across"}; }, Way::Seven},
        {"the three: down is not built", [](Driver& d) { d.refuses = {"down"}; }, Way::Seven},
        {"the seven are not built (they are only the measure)", [](Driver& d) { d.refuses = {"blur"}; }, Way::Dispatch},
        {"the window is not built", [](Driver& d) { d.refuses = {"win"}; }, Way::Flat},
        {"no small pass is built", [](Driver& d) { d.refuses = {"across", "emission"}; }, Way::Flat},
    };
    for (const Case& c : cases) {
      const std::string d = fresh(), what = c.what;
      Driver bad = good;
      c.set(bad);
      const Start a = start(bad, d), b = start(bad, d);
      ok(!a.ended && a.way == c.way && a.shown == 70, what + ": " + name(c.way) + " in the same start (" + name(a.way) + ", " + a.why + ")");
      ok(!b.ended && b.way == c.way && b.shown == 70, what + ": and in the next (" + name(b.way) + ", " + b.why + ")");
      const Start h = start(good, d);
      if (c.way == Way::Flat) ok(h.way == Way::Seven, what + ": a refusal costs the player nothing, so the seven are asked again at each start (" + name(h.way) + ")");
    }
  }

  // 3. every rung, every call, seen and unseen, in each of three starts
  struct Rung { const char* what; bool noted; WayNote n; Way stands; };
  const Rung rungs[] = {
      {"never tried", false, WayNote(), Way::Dispatch},
      {"dispatch, good", true, note(Way::Dispatch, true), Way::Dispatch},
      {"dispatch, not good yet", true, note(Way::Dispatch, false, WayNote::Ready), Way::Dispatch},
      {"three, good", true, note(Way::Three, true), Way::Three},
      {"three, not good yet", true, note(Way::Three, false, WayNote::Ready), Way::Three},
      {"seven, good", true, note(Way::Seven, true), Way::Seven},
      {"seven, not good yet", true, note(Way::Seven, false, WayNote::Ready), Way::Seven},
  };
  for (const Rung& r : rungs) {
    Plan p;
    p.pictures = WayKeeper::kPictures + 1;   // (the last call before the note says good is in it)
    const Start whole = start(good, r.noted ? card(r.n) : fresh(), p);
    ok(whole.way == r.stands && !whole.ended, std::string(r.what) + ": a healthy start stays there (" + name(whole.way) + ")");
    for (const bool seen : {true, false})
      for (int in = 0; in < 3; ++in) {
        long dark = 0, two = 0, higher = 0, deep = 0, wrong = 0, kept = 0;
        // every call of the programs, the comparisons and the first five pictures; of the later pictures, which are all alike, every 13th call. The second and third start of a row: every seventh
        for (long k = 0; k < whole.calls; k += in ? 7 : k < whole.calls_init + 60 ? 1 : 13) {
          const std::string d = r.noted ? card(r.n) : fresh();
          for (int before = 0; before < in; ++before) start(good, d, p);
          const Way stood = in ? start(good, d, p).way : r.stands;
          Driver bad = good; bad.hang_at = k; bad.watched = seen;
          const Start a = start(bad, d, p), b = start(good, d, p), c = start(good, d, p);
          if (seen && !a.ended && a.shown == 0) ++dark;                                    // the watch started it again: it must have come to pictures
          if (b.ended || b.shown != p.pictures || c.shown != p.pictures) ++two;            // the next start shows its pictures
          if (int(b.way) > int(stood)) ++higher;
          if (int(b.way) < int(stood) - (stood == Way::Dispatch ? 2 : 1)) ++deep;          // one rung; two when the dispatch was to be tried and what it stands on hung
          if (b.way != c.way) ++wrong;
          if (b.way == stood && a.hung) ++kept;   // (a later start makes fewer calls than the one that was counted)
        }
        const std::string what = std::string(r.what) + (seen ? ", seen by the watch" : ", seen by nobody") + ", start " + std::to_string(in + 1) + ": ";
        ok(dark == 0, what + "the program comes to a picture by itself (" + std::to_string(dark) + " did not)");
        ok(two == 0, what + "the next start shows all its pictures (" + std::to_string(two) + " did not)");
        ok(higher == 0 && deep == 0 && wrong == 0, what + "one rung down, and it stays there (" + std::to_string(higher) + " higher, " + std::to_string(deep) + " too deep, " + std::to_string(wrong) + " not the same twice)");
        if (seen) ok(kept == 0 || !r.noted, what + "a hang that was seen always goes down (" + std::to_string(kept) + " stayed)");   // (never tried: a hang of the seven, which are only the measure there, says nothing against the three)
      }
  }

  {   // 4
    // A thing that is only in one way's hands: never two starts without a picture, and from some start on the pictures do not stop.
    const char* things[] = {"build first", "link across", "build down", "draw first", "draw across", "draw down", "build dispatch", "link dispatch", "image", "dispatch", "barrier", "read after dispatch",
                            "read after down", "build cells", "draw emission", "draw blur", "draw halo", "read after halo"};
    for (const char* thing : things)
      for (const bool seen : {true, false}) {
        const std::string d = fresh();
        Driver bad = good; bad.hang_on = thing; bad.watched = seen;
        int dark = 0, last_dark = -1;
        Start s;
        for (int i = 0; i < 5; ++i) { s = start(bad, d); if (s.shown == 0) { ++dark; last_dark = i; } }
        ok(dark <= (seen ? 0 : 1) && last_dark <= 0 && s.shown == 70 && !s.ended && int(s.way) >= int(Way::Seven), std::string(thing) + " always hangs, " + (seen ? "seen" : "unseen") + ": " + std::to_string(dark) + " dark starts of five, then " + name(s.way) + " (" + s.why + ")");
      }
    // The dispatch hangs later: pictures were there in every start. Seen by the watch it costs one start, at any age; unseen it is the third that ends it, and after the sixtieth picture nobody
    // can know it from a player who has had enough.
    for (const long nth : {24L, 25L, 50L, 80L, 200L}) {
      Plan p; p.pictures = 300;
      const std::string d = fresh(), e = fresh();
      Driver bad = good; bad.hang_on = "dispatch"; bad.nth = nth;
      int cut = 0;
      Start s;
      for (int i = 0; i < 6; ++i) { s = start(bad, d, p); cut += s.ended; }
      ok(cut <= 1 && s.way == Way::Three && s.shown == 300, "the dispatch hangs at its " + std::to_string(nth) + "th time, seen: " + std::to_string(cut) + " starts cut short, then " + name(s.way) + " (" + s.why + ")");
      bad.watched = false;
      if (nth <= 50) {
        cut = 0;
        for (int i = 0; i < 6; ++i) { s = start(bad, e, p); cut += s.ended; }
        ok(cut <= WayNote::kInARow + 1 && s.way == Way::Three && s.shown == 300, "the same, unseen: " + std::to_string(cut) + " starts cut short, then " + name(s.way));
      }
    }
    // What every way needs hangs: no looks on this driver, but the picture, and by the watch in the first start.
    for (const char* thing : {"build win", "draw win", "swap", "texture", "send", "buffer"}) {
      const std::string d = fresh();
      Driver bad = good; bad.hang_on = thing;
      const Start a = start(bad, d), b = start(bad, d);
      ok(a.way == Way::Flat && a.shown == 70 && b.way == Way::Flat && b.shown == 70, std::string(thing) + " always hangs: the flat picture in the first start, and in the next (" + b.why + ")");
    }
  }

  {   // 5
    for (const Way w : {Way::Dispatch, Way::Three, Way::Seven}) {
      Plan early; early.pictures = 30; early.end = kSwitch;
      const std::string d = card(note(w, true)), what = name(w) + ", switched off in the first second: ";
      ok(start(good, d, early).way == w && start(good, d, early).way == w && start(good, d).way == w, what + "twice, and the way stays");
      ok(start(good, d, early).way == w && start(good, d, early).way == w && start(good, d, early).way == w, what + "a whole start between them, and it counts from the beginning");
      ok(start(good, d).way == below(w), what + "three in a row, which nothing tells from a machine that stood still: one rung down");
    }
    for (const int pictures : {0, 1, 2, WayKeeper::kPictures, WayKeeper::kPictures + 1, 200})
      for (const End end : {kClean, kSwitch}) {
        Plan p; p.pictures = pictures; p.end = end;   // (the first is dark)
        const std::string d = fresh();
        const Start a = start(good, d, p);
        const WayNote n = note_in(d);
        const bool is_good = pictures > WayKeeper::kPictures || (end == kClean && pictures >= 2);
        ok(a.way == Way::Dispatch && n.good == is_good, std::to_string(pictures) + " pictures and " + (end == kClean ? "a clean end" : "the switch") + ": " + (is_good ? "good" : "not good yet") + " (" + n.text().substr(0, 80) + ")");
        const Start b = start(good, d);
        ok(b.way == Way::Dispatch && b.reads == 0, "and the next start goes on with it, without a new trial (" + b.why + ")");
      }
    Plan dark; dark.pictures = dark.dark = 5000; dark.end = kSwitch;
    const std::string d = fresh();
    for (int i = 0; i < 4; ++i) ok(start(good, d, dark).way == Way::Dispatch, "a game without any light, ended by the switch: it says nothing against the way");
    ok(!note_in(d).good, "and nothing for it");
    Driver bad = good; bad.hang_on = "dispatch"; bad.watched = false;
    const Start h = start(bad, d), a = start(bad, d);
    ok(h.ended && a.way == Way::Three && a.shown == 70, "so that a driver that stops at the first picture with a halo costs one start");
  }

  // 6
  for (const Rung& r : rungs) {
    if (!r.noted) continue;
    for (const int age : {1, 2, 30, 61, 200}) {
      const std::string d = card(r.n), what = std::string(r.what) + ", the context lost after " + std::to_string(age) + " pictures: ";
      Plan p; p.pictures = age + 80; p.lose_at = age;
      const Way next = surer(r.stands, r.stands == Way::Seven ? Way::Seven : below(r.stands));
      const Start a = start(good, d, p);
      ok(!a.ended && a.way == next && a.shown == p.pictures, what + name(next) + " draws the new one (" + name(a.way) + ", " + a.why + ")");
      ok(a.reads == 0 && a.dispatches == 0 && a.built.count("dispatch") == 0, what + "nothing is tried or compared in a game that runs");
      ok(start(good, d).way == next, what + "and the next start");
      Plan in_new; in_new.pictures = age + 80; in_new.lose_at = age; in_new.hang_in_new = 5;
      for (const bool seen : {true, false}) {
        const std::string e = card(r.n);
        Driver bad = good; bad.watched = seen;
        const Start h = start(bad, e, in_new), b = start(good, e), c = start(good, e);
        ok(h.ended && !h.restarts && h.shown == age, what + "a hang while the new one comes up: the game is not started again");
        ok(b.shown == 70 && c.shown == 70 && int(b.way) < int(next) + (r.stands == Way::Seven && !seen ? 1 : 0), what + "and costs that start alone (" + name(b.way) + ")");
      }
    }
  }
  {
    const std::string d = fresh();
    Plan p; p.pictures = 400; p.lose_at = 100;
    Start s;
    for (int i = 0; i < 4; ++i) s = start(good, d, p);
    ok(s.way == Way::Seven && s.shown == 400, "a context lost in every start: the seven passes, never less");
  }

  {   // 7
    auto child = [&](const std::string& dir, const std::function<void()>& f) { const pid_t pid = ::fork(); if (pid == 0) { f(); ::_exit(0); } int st = 0; ::waitpid(pid, &st, 0); (void)dir; return st; };
    const Start whole = start(good, fresh());
    for (const auto stop : {Driver::kKill, Driver::kCrash}) {
      const std::string d = fresh();
      const int st = child(d, [&] { ::signal(SIGSEGV, on_crash); Driver s = good; s.hang_at = whole.calls_init / 2; s.stop = stop; start(s, d); });
      ok(WIFSIGNALED(st), "a process that is ended in its trial");
      const Start b = start(good, d);
      ok(!b.ended && b.shown == 70 && int(b.way) < int(Way::Dispatch), "the next one takes a surer way (" + b.why + ")");
    }
    // in the running game: a crash of the drawing thread in a step of the display's counts at once, anywhere else it is somebody else's
    for (const int where : {0, 1, 2}) {
      const std::string d = card(note(Way::Dispatch, true));
      const int st = child(d, [&] {
        ::signal(SIGSEGV, on_crash);
        rec::Rec R; rec::g = &R;
        Driver s = good; D = &s;
        DisplayGl dg;
        s.dg = &dg;
        WayWish w; w.mode = WayWish::Learn; w.most = Way::Dispatch; w.dir = d; w.device = "this one";
        dg.set_way(w);
        dg.set_step([](const char*) {});
        uint8_t pal[64]; std::memset(pal, 200, sizeof pal); dg.set_palette(pal); dg.set_look(kPresets[kDefaultPreset], 0);
        std::string err;
        dg.init(table(), err);
        std::vector<uint8_t> fb(160 * 144, 12);
        DrawState ds; ds.s = 4;
        for (int i = 0; i < 20; ++i) { dg.draw(ds, fb.data(), nullptr); dg.present(0, 720, 720, 40, 72, 640, 576, true); dg.shown(); }
        if (where == 0) { s.hang_on = "dispatch"; s.nth = 1; s.stop = Driver::kCrash; dg.draw(ds, fb.data(), nullptr); }
        if (where == 1) ::raise(SIGSEGV);
        if (where == 2) { dg.step("a step"); std::thread([] { ::pthread_kill(::pthread_self(), SIGSEGV); }).join(); }
      });
      ok(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV, "a crash");
      const Start b = start(good, d);
      ok(b.way == (where == 0 ? Way::Three : Way::Dispatch), std::string(where == 0 ? "inside the dispatch: one rung down" : where == 1 ? "outside of the display's steps: it says nothing" : "in another thread: it says nothing") + " (" + b.why + ")");
    }
  }

  for (const bool fuses : {true, false}) {   // the cart's own shader, that draws the cells in one pass with its picture (or does not): it runs outside of the display's steps and before the note says that a picture is in hand
    rec::Rec R; rec::g = &R;
    Driver s = good; D = &s;
    DisplayGl dg;
    s.dg = &dg;
    WayWish w; w.mode = WayWish::Learn; w.most = Way::Dispatch; w.dir = fresh();
    dg.set_way(w);
    bool in = false; int asked = 0, in_display = 0, at_risk = 0, noted = 0;
    dg.set_step([&](const char* what) { in = what != nullptr; });
    uint8_t pal[64]; std::memset(pal, 200, sizeof pal); dg.set_palette(pal); dg.set_look(kPresets[kDefaultPreset], 0);
    std::string err;
    ok(dg.init(table(), err), "a display for a cart's shader: " + err);
    dg.set_p0_hook([&](unsigned, double) { ++asked; in_display += in; at_risk += dg.keeper().in_hand(); return fuses ? 901u : 0u; });
    DrawState ds; ds.s = 4;
    for (int i = 0; i < 70; ++i) { dg.draw_gpu(ds, 901, 902, true); noted += dg.keeper().in_hand(); dg.present(0, 720, 720, 40, 72, 640, 576, true); dg.shown(); }
    ok(asked == 70 && in_display == 0 && at_risk == 0 && noted == 1 && !in && dg.keeper().settled(), "a cart's shader " + std::string(fuses ? "fused" : "not fused") + ": its work is no step of the display's (" + std::to_string(in_display) + ", " + std::to_string(at_risk) + "), the display's is noted after it, and the way becomes good");
    dg.destroy();
    rec::g = nullptr; D = nullptr;
  }

  {   // 8
    const std::string d = card(note(Way::Three, true)), file = notes(d).at(0), whole = text_of(file);
    ok(whole.size() == WayNote::kBytes && start(good, d).way == Way::Three, "unreadable, control: the whole note is taken");
    std::vector<std::pair<std::string, std::string>> bad = {{"empty", ""}, {"rubbish", std::string(WayNote::kBytes, 'x')}, {"zeros", std::string(WayNote::kBytes, '\0')}, {"longer", whole + " "}, {"another word", whole}};
    bad.back().second.replace(whole.find("three"), 5, "threE");
    for (size_t k = 1; k < whole.size(); k += 13) bad.push_back({"cut after " + std::to_string(k), whole.substr(0, k)});
    for (const auto& b : bad) {
      write(file, b.second);
      const Start s = start(good, d), t = start(good, d);
      ok(s.way == Way::Seven && s.built.count("first") == 0 && t.way == Way::Seven && note_in(d).good, "a note that is " + b.first + ": the seven passes, and a note again (" + s.why + ")");
    }
    fs::remove(file);
    fs::create_directory(file);
    { const Start s = start(good, d), t = start(good, d); ok(s.way == Way::Seven && t.way == Way::Seven && s.built.count("first") == 0, "a folder in the note's place: the seven passes, nothing tried"); }
    fs::remove(file);
    write(root + "/elsewhere", whole);
    ok(::symlink((root + "/elsewhere").c_str(), file.c_str()) == 0, "a link is planted");
    { const Start s = start(good, d); ok(s.way == Way::Seven && text_of(root + "/elsewhere") == whole && !fs::is_symlink(file), "a link in the note's place: the seven passes; what it leads to is not touched"); }
    if (::geteuid() != 0) {
      write(file, whole);
      ::chmod(file.c_str(), 0);
      { const Start s = start(good, d); ok(s.way == Way::Seven && s.built.count("first") == 0, "a note nobody may read: the seven passes"); }
      ::chmod(file.c_str(), 0600);
      ok(start(good, d).way == Way::Three, "and with the right to read it, it counts");
    }
  }
  {
    const std::string d = fresh();
    fs::create_directory(d);
    full_card(true);
    const Start a = start(good, d);   // (run() gives the card its room back at the end)
    ok(a.way == Way::Seven && a.built.count("first") == 0 && a.shown == 70 && notes(d).empty(), "a full card: the seven passes, nothing tried, no file left (" + a.why + ")");
    ok(start(good, d).way == Way::Dispatch, "with room again the start finds its way");
    const std::string e = fresh();
    Driver s = good; s.stop_card = e;
    const Start b = start(s, e), c = start(good, e);
    ok(b.way == Way::Dispatch && c.way == Way::Three && c.shown == 70, "a card that takes no more in the middle of the trial: its answer holds for this start, and the next takes a surer way (" + c.why + ")");
    write(root + "/file", "x");
    const Start f = start(good, root + "/file/under"), g = start(good, "");
    ok(f.way == Way::Seven && f.built.count("first") == 0 && g.way == Way::Seven && g.built.count("first") == 0, "no folder can be made, or none is given: the seven passes");
    Driver h7 = good; h7.hang_on = "draw blur";
    ok(start(h7, "").way == Way::Flat && start(h7, "").shown == 70, "and if those hang, without any note: the flat picture, by the watch's word to the new program");
    if (::geteuid() != 0) {
      const std::string r = fresh();
      fs::create_directory(r);
      ::chmod(r.c_str(), 0500);
      const Start h = start(good, r);
      ok(h.way == Way::Seven && h.built.count("first") == 0, "a card that cannot be written: the seven passes (" + h.why + ")");
      ::chmod(r.c_str(), 0700);
      ok(start(good, r).way == Way::Dispatch, "once it can, the start finds its way");
    }
  }
  {
    const std::string d = fresh();
    Driver slow = good; slow.dispatch_ms = 30;
    ok(start(slow, d).way == Way::Three, "another driver: the first one is slow");
    Driver other = good; other.version = "OpenGL ES 3.2 v1.r20p0-01rel0.0123456789abcdef";
    ok(start(other, d).way == Way::Dispatch && notes(d).size() == 2 && start(good, d).way == Way::Three, "another driver has a trial and a note of its own");
    Plan there; there.device = "the other one";
    ok(start(good, d, there).way == Way::Dispatch && notes(d).size() == 3 && start(good, d).way == Way::Three, "the card in the other handheld with the same driver: a trial and a note of its own");
    WayKeeper a, b;
    a.open(d, "x", "drv", "text a"); b.open(d, "x", "drv", "text b");
    ok(a.file() != b.file(), "other programs have a note of their own");
    for (const char* v : {"OpenGL ES 2.0 x", "OpenGL ES 3.0 x"}) { Driver o = good; o.version = v; const std::string e = fresh(); const Start s = start(o, e), t = start(o, e); ok(s.way == Way::Three && t.way == Way::Three && s.built.count("dispatch") == 0 && t.reads == 0, std::string("no compute shaders: the three passes: ") + v + " (" + s.why + ")"); }
  }

  {   // 9
    Plan known; known.mode = WayWish::Known;
    const std::string d = fresh();
    Driver slow = good; slow.dispatch_ms = 30;   // (the known chip is not timed)
    const Start a = start(slow, d, known), b = start(slow, d, known);
    ok(a.way == Way::Dispatch && a.reads == 4 && a.built.count("cells") == 0 && b.way == Way::Dispatch && b.reads == 0 && b.dispatches == 0, "a known chip: compared at the first start, not at the next (" + a.why + "; " + b.why + ")");
    const std::string told = text_of(notes(d).at(0));
    Plan early = known; early.pictures = 30; early.end = kSwitch;
    for (int i = 0; i < 4; ++i) start(slow, d, early);
    Plan lose = known; lose.lose_at = 100; lose.pictures = 200;
    const Start l = start(slow, d, lose);
    ok(l.reads == 0 && start(slow, d, known).way == Way::Dispatch && l.way == Way::Dispatch && text_of(notes(d).at(0)) == told, "a known chip: no start writes again, the switch and a lost context say nothing against it");
    write(notes(d).at(0), "rubbish");
    { const Start s = start(slow, d, known); ok(s.way == Way::Dispatch && s.reads == 4, "a known chip with a note that cannot be read: compared again"); }
    ok(start(slow, d, known).reads == 0, "and noted again");
    const std::string e = fresh();
    Driver bad = good; bad.wrong = 1;
    ok(start(bad, e, known).way == Way::Three && start(good, e, known).way == Way::Three, "a known chip that draws it wrong: the passes, and noted");
    ok(start(good, "", known).way == Way::Dispatch, "a known chip without a folder: compared at every start");
  }

#if defined(__linux__)
  {   // 10
    auto restarted = [&](const std::string& dir, const char* thing) {
      const pid_t pid = ::fork();
      if (pid == 0) { ::unsetenv("EMBER_HALO"); ::unsetenv("EMBER_HALO_MOST"); ::execl("/proc/self/exe", argv[0], "--start", dir.c_str(), thing, (char*)nullptr); ::_exit(9); }
      int st = 0;
      ::waitpid(pid, &st, 0);
      return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    };
    for (const auto& c : std::vector<std::pair<const char*, Way>>{{"none", Way::Dispatch}, {"build dispatch", Way::Three}, {"draw down", Way::Seven}, {"build win", Way::Flat}}) {
      const std::string d = fresh();
      const int code = restarted(d, c.first);
      ok(code == 10 + int(c.second), std::string("the real watch, ") + c.first + " never comes back: the program is there again with " + name(c.second) + " and nothing of the old one open (" + std::to_string(code) + ")");
    }
    write(root + "/nofolder", "x");
    ok(restarted(root + "/nofolder/x", "draw blur") == 10 + int(Way::Flat), "and without a note");
  }
#endif
  {
    std::atomic<int> acted{0}, back{0};
    ember::pocket::DriverWatch w(40, [&](const char*, const ember::pocket::DriverWatch::Still&) { ++acted; }, [&] { ++back; });
    w.step("slow");
    while (acted == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    w.step(nullptr);
    ok(acted == 1 && back == 1, "a step that is only slow: given up once, and taken back when it returns");
    ember::pocket::DriverWatch quiet(600000, [&](const char*, const ember::pocket::DriverWatch::Still&) { acted = 99; }, [&] { back = 99; });
    for (int i = 0; i < 1000; ++i) { quiet.step("a step"); quiet.step(nullptr); }
    ok(acted == 1 && back == 1, "steps that come back are left alone");
  }

  {   // 11. what the host asks for
    const char* r13 = "OpenGL ES 3.2 v1.r13p0-01rel0.0123456789abcdef"; const char* r6 = "OpenGL ES 3.2 v1.r6p0-01rel0.0123456789abcdef";
    auto is = [](const WayWish& w, WayWish::Mode m, Way most) { return w.mode == m && w.most == most; };
    for (const char* e : {(const char*)nullptr, ""}) {
      ok(is(way_wish(e, nullptr, "Mali-G31", r13), WayWish::Known, Way::Dispatch), "the chip and driver that were measured are known: the dispatch");
      for (const char* v : {r6, "OpenGL ES 3.2 v1.r12p0-01rel0.0123", "OpenGL ES 3.2 v1.r20p0-01rel0.0123", "OpenGL ES 3.2 v1.g2p0-01eac0.0123", "OpenGL ES 3.1 Mesa 22.3.6", ""})
        ok(is(way_wish(e, nullptr, "Mali-G31", v), WayWish::Pinned, Way::Seven), std::string("another driver of the same chip draws as it did, with the seven passes: ") + v);
      for (const char* r : {"Mali-G52", "Mali-400 MP", "Mali-T860", "AMD Radeon Graphics", "Adreno (TM) 630", "llvmpipe (LLVM 15.0.6, 256 bits)", "Google SwiftShader", ""})
        ok(is(way_wish(e, "dispatch", r, r13), WayWish::Pinned, Way::Seven), std::string("another chip as well, whatever a restart once said: ") + r);
    }
    for (const char* r : {"Mali-G31", "llvmpipe"}) for (const char* v : {r13, r6}) {
      for (const auto& w : std::vector<std::pair<const char*, Way>>{{"compute", Way::Dispatch}, {"dispatch", Way::Dispatch}, {"gpu", Way::Three}, {"cpu", Way::Three}, {"three", Way::Three}, {"seven", Way::Seven}, {"flat", Way::Flat}})
        ok(is(way_wish(w.first, "flat", r, v), WayWish::Pinned, w.second), std::string("a word is taken as it is: ") + w.first);
      ok(is(way_wish("try", nullptr, r, v), WayWish::Learn, Way::Dispatch) && is(way_wish("try", "seven", r, v), WayWish::Learn, Way::Seven), "EMBER_HALO=try asks for the trial on any chip; the program that took the place of one that hung goes no higher");
    }
  }
  {   // 12. a driver nobody has tried, and no word: the old seven passes and nothing else, in every start
    const std::string dir = fresh();
    fs::create_directory(dir);
    Driver d = good;   // (r6p0, the two ArkOS handhelds')
    const WayWish asked = way_wish(nullptr, nullptr, "Mali-G31", d.version);
    ok(start(good, dir).way == Way::Dispatch && notes(dir).size() == 1, "(a trial was asked for here once, and its note is on the card)");
    const std::string left = text_of(notes(dir).at(0));
    std::vector<std::string> first;
    for (int again = 0; again < 3; ++again) {
      rec::Rec R; rec::g = &R; D = &d;
      d.calls = d.reads = d.dispatches = 0; d.built.clear(); d.things.clear(); d.of.clear();
      DisplayGl dg;
      d.dg = &dg;
      WayWish w = asked; w.dir = dir; w.device = "this one";
      dg.set_way(w);
      int steps = 0;
      dg.set_step([&](const char*) { ++steps; });
      uint8_t pal[64]; std::memset(pal, 200, sizeof pal); dg.set_palette(pal); dg.set_look(kPresets[kDefaultPreset], 0);
      std::string err;
      ok(dg.init(table(), err) && dg.way() == Way::Seven, "no word: the seven passes (" + dg.way_why() + ")");
      const std::map<std::string, long> want = {{"blit", 1}, {"blur", 1}, {"cells", 1}, {"emission", 1}, {"flat", 1}, {"halo", 1}, {"vertex", 7}, {"win", 1}};
      ok(d.built == want, "no word: the programs of the seven passes are built, and no other");
      ok(d.reads == 0 && std::count_if(d.things.begin(), d.things.end(), [](const std::string& t) { return t.compare(0, 4, "draw") == 0; }) == 0, "no word: nothing is drawn, read back or compared at a start");
      std::vector<uint8_t> fb(160 * 144, 12);
      DrawState ds; ds.s = 4;
      for (int i = 0; i < 70; ++i) {
        fb[size_t(i)] = 13;
        const size_t at = d.things.size();
        dg.draw(ds, fb.data(), nullptr); dg.present(0, 720, 720, 40, 72, 640, 576, true); dg.shown();
        std::string drew;
        for (size_t k = at; k < d.things.size(); ++k) if (d.things[k].compare(0, 5, "draw ") == 0) drew += d.things[k].substr(5) + " ";
        if (i < 2 || i == 69) ok(drew == "cells emission blur blur blur blur halo win " || drew == "cells emission blur blur halo win ", "no word: a picture is the seven passes (" + drew + ")");
      }
      if (again == 1) {   // a lost context: the same again
        dg.context_lost();
        R = rec::Rec(); d.of.clear(); d.built.clear();
        ok(dg.init(table(), err) && dg.way() == Way::Seven && d.built == want, "no word, a lost context: the seven again");
      }
      ok(d.reads == 0 && d.dispatches == 0, "no word: no picture is read back or waited for");
      dg.destroy();
      if (again == 0) first = d.things; else if (again == 2) ok(d.things == first, "no word: every start makes the same calls");
      rec::g = nullptr; D = nullptr;
      ok(notes(dir).size() == 1 && text_of(notes(dir).at(0)) == left, "no word: no note is written, and the one a trial left is not touched");
    }
    ok(start(good, dir).reads == 0, "and the trial, asked for again, goes on from its note");
  }
  {   // 13. what a trial leaves is the trial's: the known chip has a note of its own
    const std::string dir = fresh();
    Driver d = good; d.hang_on = "build dispatch";
    Plan known; known.mode = WayWish::Known;
    ok(start(d, dir).way == Way::Three && start(good, dir, known).way == Way::Dispatch && start(good, dir).way == Way::Three, "a trial that went wrong on the known chip: without the word it draws with the dispatch as before");
  }

  std::printf("%d checks, %d failed\n", g_checks, g_fails);
  std::printf(g_fails ? "display_way_test: FAIL\n" : "display_way_test: PASS\n");
  return tidy::done(g_fails ? 1 : 0);
}
#else
int main() { std::printf("display_way_test: needs a POSIX system\ndisplay_way_test: PASS\n"); return 0; }
#endif
