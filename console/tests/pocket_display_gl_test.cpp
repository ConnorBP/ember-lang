// pocket_display_gl_test --repo ROOT [--expected-dir DIR] [--list-egl-devices]
// pocket_display_gl_test --compare-window W.ppm --state S.bin --border B --width N --height N [--outside-of REF.ppm] [--fit]   (see compare_window)
// DisplayGl (console/display/display_gl.*) on a REAL GLES2 context: an EGL surfaceless context (Mesa llvmpipe by default), an
// FBO standing in for the window. The EGL library is dlopen'ed (no link-time EGL/GL) and every GL entry point comes from
// eglGetProcAddress, the same way the SDL frontend loads them with SDL_GL_GetProcAddress.
//   (a) the seven expected images (console/tests/display_expected, made by tools/display/make_native_expected.py from ref.py), FX on
//   (b) FX off is byte-exact against the C++ LUT expansion at s = 2, 3, 4 with a backlight level and the light plane
//   (c) the Calm flash gain 0.64: |out - round(out1 * sqrt(0.64))| <= 1, FX on and FX off
//   (d) the window through present(): FX off equals shell::compose_window(draw_border(...)) byte for byte at the handheld 640x480,
//       handheld 720x720 and full 1080x1920 hints; FX on keeps the CPU border outside the screen rect and the bare picture (within 1) inside;
//       update_border_rect on the controls band after a pressed-state change equals a full border upload.
//   (e) draw_gpu(): a picture a shader drew into two textures (index, light plane) gives the same bytes as the same picture uploaded.
//   (f) set_halo_compute(): the halo in one compute dispatch against the reference of (a) and against the passes (at most 3 of 255 apart).
//   (h) a film: only the rows that changed are sent; each picture byte for byte the one a display draws that has seen nothing, and the dispatch beside it.
//   (g) begin_now() / begun_done(): the chip is told to begin with a big picture; asked with a wait it is through, asked at once it is not always.
// Exit 77 (ctest SKIP) when no GL context can be made (the reason is printed); EMBER_REQUIRE_GL=1 turns that into exit 1.
// Prints "pocket_display_gl_test: PASS" on success.
//
// Tolerance of (a), the same two-tier idea as tools/display/gl/compare.py. A GPU is not bit-exact with ref.py: ref.py rounds every
// FBO to 8 bits and models GL's bilinear fetch with doubles, a GPU (and llvmpipe's fixed-point texture unit) differs in the last
// bit of some taps. Measured on llvmpipe (x86-64 and arm64 under qemu): pixels without bloom (alpha 255 in the PNG) differ by at
// most 1 with a mean <= 0.017; pixels the bloom touches (alpha 254) by at most 3 with a mean <= 0.558 (arm64 is the worst; the
// worst case is home_night_raw, glow, backlight level 30 + light plane, s = 3; home_night glow s = 6 gives 0.508).
// Since the window pass of 2026-12-22 (plan_DISPLAY.md 17; ref.py still works the picture out the old way): without bloom at most 2 with a
// mean <= 0.024, with bloom at most 3 with a mean <= 0.376 on x86-64. The limits below did not have to move.
// The limits sit just above that (non-bloom max 2 / mean 0.08, bloom max 4 / mean 0.75: 1.34x headroom on the bloom mean). They are
// wider than the web's documented 2/255 (SwiftShader, one run): this test must hold on llvmpipe on x86-64 and arm64, whose bloom
// taps reach 3, and tools/display/gl/compare.py asserts no threshold, so the limits rest on measurement only (a newer CI Mesa is
// unmeasured). Coarse defects land far outside:
// a wrong cell gap (0.22 for 0.24), vignette (0.20 for 0.25) or a backlight level off by one give a non-bloom max of 3 or a mean
// >= 0.15, and a dropped k1 or k2 gives a bloom mean >= 1.37. Small parameter drift (a 1% change of a gain) is below GPU noise
// here; it is caught by pocket_display_test's exact vectors (preset table, pass plan, uniforms), not by this image comparison.
#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "display_core.hpp"
#include "display_gl.hpp"
#include "json_lite.hpp"
#include "png_lite.hpp"
#include "shell_layout.hpp"
#include "shell_raster.hpp"
#include "../native/pocket_status.hpp"
#if defined(__unix__) || defined(__APPLE__)
#include "../../tools/test_tmp/tidy.h"
#endif

using namespace ember::display;

static int g_checks = 0, g_fails = 0;
static void ok(bool cond, const std::string& what) {
  ++g_checks;
  if (!cond) {
    ++g_fails;
    if (g_fails <= 40) std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

static bool read_file(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}
static std::string hex8(uint32_t v) {
  char b[16];
  std::snprintf(b, sizeof b, "%08x", v);
  return b;
}

// ---- EGL, dlopen'ed ---------------------------------------------------------------------------------------------------------
typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLContext;
typedef void* EGLSurface;
typedef void* EGLDeviceEXT;
typedef int EGLint;
typedef unsigned EGLBoolean;
typedef unsigned EGLenum;
enum : int {
  kEglPlatformSurfacelessMesa = 0x31DD, kEglNone = 0x3038, kEglRenderableType = 0x3040, kEglOpenglEs2Bit = 0x0004,
  kEglSurfaceType = 0x3033, kEglPbufferBit = 0x0001, kEglOpenglEsApi = 0x30A0, kEglContextClientVersion = 0x3098,
  kEglExtensions = 0x3055, kEglVendor = 0x3053, kEglVersion = 0x3054,
};

struct Egl {
  void* lib = nullptr;
  void* (*get_proc)(const char*) = nullptr;
  EGLBoolean (*initialize)(EGLDisplay, EGLint*, EGLint*) = nullptr;
  EGLBoolean (*bind_api)(EGLenum) = nullptr;
  EGLBoolean (*choose_config)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) = nullptr;
  EGLContext (*create_context)(EGLDisplay, EGLConfig, EGLContext, const EGLint*) = nullptr;
  EGLBoolean (*make_current)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
  const char* (*query_string)(EGLDisplay, EGLint) = nullptr;
  EGLint (*get_error)() = nullptr;
  EGLBoolean (*destroy_context)(EGLDisplay, EGLContext) = nullptr;
  EGLBoolean (*terminate)(EGLDisplay) = nullptr;
  EGLBoolean (*release_thread)() = nullptr;
  EGLDisplay (*get_platform_display_ext)(EGLenum, void*, const EGLint*) = nullptr;
  EGLBoolean (*query_devices_ext)(EGLint, EGLDeviceEXT*, EGLint*) = nullptr;
  const char* (*query_device_string_ext)(EGLDeviceEXT, EGLint) = nullptr;
  EGLDisplay dpy = nullptr;
  EGLContext ctx = nullptr;
  bool inited = false;

  // Explicit teardown on every exit path after the context exists: radeonsi crashes at process exit without it.
  void teardown() {
    if (dpy && make_current) make_current(dpy, nullptr, nullptr, nullptr);
    if (dpy && ctx && destroy_context) destroy_context(dpy, ctx);
    ctx = nullptr;
    if (dpy && inited && terminate) terminate(dpy);
    dpy = nullptr;
    inited = false;
    if (release_thread) release_thread();
  }
  ~Egl() { teardown(); }

  bool open(std::string& why) {
    lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
      const char* e = dlerror();
      why = std::string("libEGL.so.1 not found (") + (e ? e : "?") + ")";
      return false;
    }
    get_proc = reinterpret_cast<void* (*)(const char*)>(dlsym(lib, "eglGetProcAddress"));
    if (!get_proc) { why = "eglGetProcAddress missing"; return false; }
#define EGLFN(member, name) member = reinterpret_cast<decltype(member)>(get_proc(name))
    EGLFN(initialize, "eglInitialize");
    EGLFN(bind_api, "eglBindAPI");
    EGLFN(choose_config, "eglChooseConfig");
    EGLFN(create_context, "eglCreateContext");
    EGLFN(make_current, "eglMakeCurrent");
    EGLFN(query_string, "eglQueryString");
    EGLFN(get_error, "eglGetError");
    EGLFN(destroy_context, "eglDestroyContext");
    EGLFN(terminate, "eglTerminate");
    EGLFN(release_thread, "eglReleaseThread");
    EGLFN(get_platform_display_ext, "eglGetPlatformDisplayEXT");
    EGLFN(query_devices_ext, "eglQueryDevicesEXT");
    EGLFN(query_device_string_ext, "eglQueryDeviceStringEXT");
#undef EGLFN
    if (!initialize || !bind_api || !choose_config || !create_context || !make_current || !query_string || !get_error || !destroy_context ||
        !terminate || !release_thread) {
      why = "libEGL lacks core entry points";
      return false;
    }
    return true;
  }

  // A surfaceless GLES2 context (no window system), made current with no surface.
  bool make_context(std::string& why) {
    if (!get_platform_display_ext) { why = "no eglGetPlatformDisplayEXT"; return false; }
    dpy = get_platform_display_ext(kEglPlatformSurfacelessMesa, nullptr, nullptr);
    if (!dpy) { why = "no EGL surfaceless display"; return false; }
    EGLint maj = 0, min = 0;
    if (!initialize(dpy, &maj, &min)) {
      char b[64];
      std::snprintf(b, sizeof b, "eglInitialize failed (0x%x)", (unsigned)get_error());
      why = b;
      dpy = nullptr;
      return false;
    }
    inited = true;
    std::printf("EGL %d.%d vendor=%s version=%s\n", maj, min, query_string(dpy, kEglVendor), query_string(dpy, kEglVersion));
    bind_api(kEglOpenglEsApi);
    // Without EGL_PBUFFER_BIT a surfaceless display reports 0 configs.
    const EGLint cattr[] = {kEglSurfaceType, kEglPbufferBit, kEglRenderableType, kEglOpenglEs2Bit, kEglNone};
    EGLConfig cfg = nullptr;
    EGLint n = 0;
    if (!choose_config(dpy, cattr, &cfg, 1, &n) || n < 1) { why = "no GLES2 EGL config"; return false; }
    const EGLint ctxattr[] = {kEglContextClientVersion, 2, kEglNone};
    ctx = create_context(dpy, cfg, nullptr, ctxattr);
    if (!ctx) {
      char b[64];
      std::snprintf(b, sizeof b, "eglCreateContext failed (0x%x)", (unsigned)get_error());
      why = b;
      return false;
    }
    if (!make_current(dpy, nullptr, nullptr, ctx)) {
      char b[64];
      std::snprintf(b, sizeof b, "eglMakeCurrent failed (0x%x)", (unsigned)get_error());
      why = b;
      return false;
    }
    return true;
  }
};

static void* egl_loader(const char* name, void* user) { return static_cast<Egl*>(user)->get_proc(name); }

static int no_gl(const std::string& why) {
  const char* req = std::getenv("EMBER_REQUIRE_GL");
  if (req && req[0] == '1') {
    std::printf("pocket_display_gl_test: FAIL: no GLES2 context (%s) and EMBER_REQUIRE_GL=1\n", why.c_str());
    return 1;
  }
  std::printf("pocket_display_gl_test: SKIP: no GLES2 context (%s)\n", why.c_str());
  return 77;
}

static int list_devices() {
  Egl e;
  std::string why;
  if (!e.open(why) || !e.query_devices_ext || !e.query_device_string_ext) { std::printf("software=none\n"); return 0; }
  EGLDeviceEXT devs[16];
  EGLint n = 0;
  if (!e.query_devices_ext(16, devs, &n)) n = 0;
  int sw = -1;
  for (int i = 0; i < n; ++i) {
    const char* x = e.query_device_string_ext(devs[i], kEglExtensions);
    std::printf("device %d: %s\n", i, x ? x : "(no extensions)");
    if (sw < 0 && x && std::strstr(x, "EGL_MESA_device_software")) sw = i;
  }
  if (sw >= 0) std::printf("software=%d\n", sw);
  else std::printf("software=none\n");
  return 0;
}

// ---- helpers ----------------------------------------------------------------------------------------------------------------
static const int kW = 160, kH = 144;

struct Win {   // an RGBA texture + FBO that plays the window
  gl::Gles2* g = nullptr;
  unsigned tex = 0, fbo = 0;
  int w = 0, h = 0;
  bool make(gl::Gles2& gl_, int w_, int h_) {
    g = &gl_;
    w = w_;
    h = h_;
    g->GenTextures(1, &tex);
    g->BindTexture(gl::TEXTURE_2D, tex);
    g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::NEAREST);
    g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::NEAREST);
    g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP_TO_EDGE);
    g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP_TO_EDGE);
    g->TexImage2D(gl::TEXTURE_2D, 0, gl::RGBA, w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
    g->GenFramebuffers(1, &fbo);
    g->BindFramebuffer(gl::FRAMEBUFFER, fbo);
    g->FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, tex, 0);
    const bool done = g->CheckFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    g->BindFramebuffer(gl::FRAMEBUFFER, 0);
    return done;
  }
  void destroy() {
    if (!g) return;
    if (fbo) g->DeleteFramebuffers(1, &fbo);
    if (tex) g->DeleteTextures(1, &tex);
    fbo = tex = 0;
  }
};

struct Rig {
  gl::Gles2 g;
  DisplayGl dg;
  uint8_t pal[64] = {};
  uint8_t plane[kW * kH] = {};
  bool look_set = false;

  void set_look(int look) {
    dg.set_look(preset_for_look(look), 0);
    look_set = true;
  }
};

// Draw through DisplayGl and read the composite back at 1:1 (a bare window of exactly 160s x 144s, nearest).
static bool render_composite(Rig& r, const DrawState& st, const uint8_t* fb, const uint8_t* plane, std::vector<uint8_t>& rgba) {
  r.dg.draw(st, fb, plane);
  r.dg.clear_border();
  Win win;
  const bool made = win.make(r.g, kW * st.s, kH * st.s);
  bool good = made;
  if (made) {
    r.dg.present(win.fbo, win.w, win.h, 0, 0, win.w, win.h, true);
    good = r.dg.read_pixels(win.fbo, 0, 0, win.w, win.h, rgba);
  }
  win.destroy();
  return good;
}

struct Stats {
  long n_plain = 0, n_bloom = 0;
  double sum_plain = 0, sum_bloom = 0;
  int max_plain = 0, max_bloom = 0;
  double mean_plain() const { return n_plain ? sum_plain / double(n_plain) : 0; }
  double mean_bloom() const { return n_bloom ? sum_bloom / double(n_bloom) : 0; }
  double mean_all() const { return (n_plain + n_bloom) ? (sum_plain + sum_bloom) / double(n_plain + n_bloom) : 0; }
};

struct Case {
  std::string name, frame, look, png;
  int level = 100, s = 3;
  bool plane = false;
  std::string fnv;
};

static bool load_frame(const std::string& repo, const std::string& frame, std::vector<uint8_t>& fb) {
  if (!read_file(repo + "/tools/display/frames/" + frame + ".idx", fb) || fb.size() != size_t(kW) * kH) return false;
  for (auto& v : fb) v = uint8_t(v & 15);   // ref.load_idx does the same
  return true;
}

// The flat picture: the LUT row of every pixel (the light plane's value when it is <= 100, else the backlight level).
static std::vector<uint8_t> flat_rgb(const uint8_t* pal64, int look, int level, bool use_plane, const uint8_t* plane, const std::vector<uint8_t>& fb, int s) {
  static uint8_t lut[kLutBytes];
  build_lut(pal64, preset_for_look(look), 0, lut);
  std::vector<uint8_t> out(size_t(kW) * s * kH * s * 3);
  for (int y = 0; y < kH * s; ++y) {
    for (int x = 0; x < kW * s; ++x) {
      const int i = (y / s) * kW + (x / s);
      int row = level;
      if (use_plane && plane[i] <= 100) row = plane[i];
      const uint8_t* c = &lut[(size_t(row) * 16 + fb[i]) * 4];
      uint8_t* o = &out[(size_t(y) * kW * s + x) * 3];
      o[0] = c[0]; o[1] = c[1]; o[2] = c[2];
    }
  }
  return out;
}

static int run(Egl& egl, const std::string& repo, const std::string& exp_dir) {
  Rig rig;
  std::string err, missing;
  if (!rig.g.load(egl_loader, &egl, missing)) return no_gl("GLES2 entry points missing: " + missing);
  if (!rig.dg.init(rig.g, err)) {
    std::printf("pocket_display_gl_test: FAIL: DisplayGl::init: %s\n", err.c_str());
    rig.dg.destroy();
    return 1;
  }
  struct Cleanup { DisplayGl& d; ~Cleanup() { d.destroy(); } } cleanup{rig.dg};
  const DisplayGl::Info& info = rig.dg.info();
  std::printf("GL renderer=%s version=%s highp=%d max_tex=%d bloom_ok=%d init_gl_error=0x%x\n", info.renderer.c_str(), info.version.c_str(),
              info.highp ? 1 : 0, info.max_tex, info.bloom_ok ? 1 : 0, info.init_gl_error);
  ok(info.bloom_ok, "the bloom targets are framebuffer-complete");

  // ---- the expected set ----
  std::vector<uint8_t> raw;
  if (!read_file(exp_dir + "/cases.json", raw)) { std::fprintf(stderr, "cannot read %s/cases.json\n", exp_dir.c_str()); return 1; }
  jl::Value meta;
  if (!jl::parse(std::string(raw.begin(), raw.end()), meta)) { std::fprintf(stderr, "cases.json: parse error\n"); return 1; }
  bool stale = false;
  for (const auto& kv : meta.at("inputs").o) {
    std::string path = repo + "/" + kv.first;
    const std::string pre = "console/tests/display_expected/";
    if (kv.first.compare(0, pre.size(), pre) == 0) path = exp_dir + "/" + kv.first.substr(pre.size());
    std::vector<uint8_t> b;
    if (!read_file(path, b) || hex8(fnv1a32(b.data(), b.size())) != kv.second.s) {
      std::fprintf(stderr, "input differs from cases.json: %s\n", kv.first.c_str());
      stale = true;
    }
  }
  if (stale) {
    std::printf("pocket_display_gl_test: FAIL: expected images are stale: regenerate with tools/display/make_native_expected.py\n");
    return 1;
  }
  std::vector<uint8_t> palb, planeb;
  if (!read_file(exp_dir + "/palette.rgba", palb) || palb.size() != 64 || !read_file(exp_dir + "/plane_adopt.bin", planeb) ||
      planeb.size() != size_t(kW) * kH) {
    std::fprintf(stderr, "palette.rgba / plane_adopt.bin missing or the wrong size\n");
    return 1;
  }
  std::memcpy(rig.pal, palb.data(), 64);
  std::memcpy(rig.plane, planeb.data(), planeb.size());
  rig.dg.set_palette(rig.pal);

  // ---- (a) the expected images ----
  std::printf("-- (a) expected images, FX on (non-bloom: max<=2 mean<=0.08; bloom: max<=4 mean<=0.75)\n");
  const jl::Value& cases = meta.at("cases");
  std::vector<std::pair<std::string, Stats>> all_stats;
  Rig seven;   // the seven passes of 2026, what a start falls back to (display_way.hpp): the same reference, the same limits, and close to the three
  {
    seven.g = rig.g;
    WayWish w;
    w.most = Way::Seven;
    seven.dg.set_way(w);
    ok(seven.dg.init(seven.g, err) && seven.dg.way() == Way::Seven && seven.dg.info().bloom_ok, "a display that draws by the seven passes: " + err);
    std::memcpy(seven.pal, palb.data(), 64);
    std::memcpy(seven.plane, planeb.data(), planeb.size());
    seven.dg.set_palette(seven.pal);
    seven.dg.set_halo_cpu(false);
  }
  Cleanup cleanup7{seven.dg};
  int seven_apart = 0;
  for (size_t ci = 0; ci < cases.size(); ++ci) {
    const jl::Value& cj = cases.at(ci);
    Case c;
    c.name = cj.at("name").s; c.frame = cj.at("frame").s; c.look = cj.at("look").s; c.png = cj.at("png").s;
    c.level = cj.at("level").i(); c.s = cj.at("s").i(); c.plane = cj.at("plane").b; c.fnv = cj.at("fnv").s;
    std::vector<uint8_t> pngb, fb;
    png_lite::Image img;
    if (!read_file(exp_dir + "/" + c.png, pngb) || !png_lite::decode(pngb.data(), pngb.size(), img, err)) {
      ok(false, c.name + ": cannot decode " + c.png + " (" + err + ")");
      continue;
    }
    if (hex8(fnv1a32(img.rgba.data(), img.rgba.size())) != c.fnv) {
      ok(false, c.name + ": decoded pixels do not match the FNV in cases.json");
      continue;
    }
    if (img.w != kW * c.s || img.h != kH * c.s || !load_frame(repo, c.frame, fb)) { ok(false, c.name + ": bad size or frame"); continue; }
    int look = 0;
    if (!parse_look(c.look, look)) { ok(false, c.name + ": unknown look " + c.look); continue; }
    rig.set_look(look);
    DrawState st;
    st.level = c.level; st.plane = c.plane; st.s = c.s; st.fx = true;
    std::vector<uint8_t> got;
    if (!render_composite(rig, st, fb.data(), c.plane ? rig.plane : nullptr, got)) { ok(false, c.name + ": GL render/readback failed"); continue; }
    Stats S;
    for (size_t p = 0; p < size_t(img.w) * img.h; ++p) {
      const bool bloom = img.rgba[p * 4 + 3] == 254;
      for (int ch = 0; ch < 3; ++ch) {
        const int d = std::abs(int(got[p * 4 + ch]) - int(img.rgba[p * 4 + ch]));
        if (bloom) { S.sum_bloom += d; ++S.n_bloom; S.max_bloom = std::max(S.max_bloom, d); }
        else { S.sum_plain += d; ++S.n_plain; S.max_plain = std::max(S.max_plain, d); }
      }
    }
    std::printf("%-34s non-bloom max %d mean %.4f (%ld) | bloom max %d mean %.4f (%ld) | all mean %.4f\n", c.name.c_str(), S.max_plain,
                S.mean_plain(), S.n_plain / 3, S.max_bloom, S.mean_bloom(), S.n_bloom / 3, S.mean_all());
    all_stats.emplace_back(c.name, S);
    {
      const bool was_cpu = rig.dg.halo_cpu();
      rig.dg.set_halo_cpu(false);
      seven.set_look(look);
      std::vector<uint8_t> old, three;
      const bool made = render_composite(seven, st, fb.data(), c.plane ? seven.plane : nullptr, old) && render_composite(rig, st, fb.data(), c.plane ? rig.plane : nullptr, three);
      rig.dg.set_halo_cpu(was_cpu);
      ok(made && old.size() == img.rgba.size() && three.size() == old.size(), c.name + ": the seven passes render");
      Stats T;
      for (size_t p = 0; made && p < size_t(img.w) * img.h; ++p) {
        const bool bloom = img.rgba[p * 4 + 3] == 254;
        for (int ch = 0; ch < 3; ++ch) {
          const int d = std::abs(int(old[p * 4 + ch]) - int(img.rgba[p * 4 + ch]));
          if (bloom) { T.sum_bloom += d; ++T.n_bloom; T.max_bloom = std::max(T.max_bloom, d); }
          else { T.sum_plain += d; ++T.n_plain; T.max_plain = std::max(T.max_plain, d); }
          seven_apart = std::max(seven_apart, std::abs(int(old[p * 4 + ch]) - int(three[p * 4 + ch])));
        }
      }
      std::printf("%-34s  the seven passes: non-bloom max %d mean %.4f | bloom max %d mean %.4f\n", "", T.max_plain, T.mean_plain(), T.max_bloom, T.mean_bloom());
      ok(T.max_plain <= 2 && T.mean_plain() <= 0.08 && T.max_bloom <= 4 && T.mean_bloom() <= 0.75, c.name + ": the seven passes keep the limits");
    }
    // the same picture with the halo in one compute dispatch, against the reference with the same limits
    {
      const bool was_cpu = rig.dg.halo_cpu();
      rig.dg.set_halo_cpu(false);
      rig.dg.set_halo_compute(true);
      std::vector<uint8_t> cs;
      const bool made = render_composite(rig, st, fb.data(), c.plane ? rig.plane : nullptr, cs);
      if (rig.dg.halo_compute_on()) {
        Stats T;
        for (size_t p = 0; made && cs.size() == got.size() && p < size_t(img.w) * img.h; ++p) {
          const bool bloom = img.rgba[p * 4 + 3] == 254;
          for (int ch = 0; ch < 3; ++ch) {
            const int d = std::abs(int(cs[p * 4 + ch]) - int(img.rgba[p * 4 + ch]));
            if (bloom) { T.sum_bloom += d; ++T.n_bloom; T.max_bloom = std::max(T.max_bloom, d); }
            else { T.sum_plain += d; ++T.n_plain; T.max_plain = std::max(T.max_plain, d); }
          }
        }
        std::printf("%-34s  halo in one dispatch: non-bloom max %d mean %.4f | bloom max %d mean %.4f\n", "", T.max_plain, T.mean_plain(), T.max_bloom, T.mean_bloom());
        ok(made && cs.size() == got.size() && T.max_plain <= 2 && T.mean_plain() <= 0.08 && T.max_bloom <= 4 && T.mean_bloom() <= 0.75, c.name + ": the halo in one dispatch keeps the limits");
        ok(T.mean_bloom() <= S.mean_bloom() + 0.01, c.name + ": the halo in one dispatch is as near to the reference as the passes are");
      }
      rig.dg.set_halo_compute(false);
      rig.dg.set_halo_cpu(was_cpu);
    }
    // the same picture the other way (the processor's halo against the GPU passes), with the limits of the reference
    {
      rig.dg.set_halo_cpu(!rig.dg.halo_cpu());
      std::vector<uint8_t> other;
      const bool made = render_composite(rig, st, fb.data(), c.plane ? rig.plane : nullptr, other);
      rig.dg.set_halo_cpu(!rig.dg.halo_cpu());
      ok(made && other.size() == got.size(), c.name + ": the other halo way renders");
      if (made && other.size() == got.size()) {
        Stats T;
        for (size_t p = 0; p < size_t(img.w) * img.h; ++p) {
          const bool bloom = img.rgba[p * 4 + 3] == 254;
          for (int ch = 0; ch < 3; ++ch) {
            const int d = std::abs(int(got[p * 4 + ch]) - int(other[p * 4 + ch]));
            if (bloom) { T.sum_bloom += d; ++T.n_bloom; T.max_bloom = std::max(T.max_bloom, d); }
            else { T.sum_plain += d; ++T.n_plain; T.max_plain = std::max(T.max_plain, d); }
          }
        }
        std::printf("%-34s  cpu halo vs gpu passes: non-bloom max %d mean %.4f | bloom max %d mean %.4f\n", "", T.max_plain, T.mean_plain(), T.max_bloom, T.mean_bloom());
        ok(T.max_plain <= 2 && T.mean_plain() <= 0.08, c.name + ": the two halo ways, non-bloom pixels");
        ok(T.max_bloom <= 4 && T.mean_bloom() <= 0.75, c.name + ": the two halo ways, glowing pixels");
      }
    }
  }
  ok(all_stats.size() == cases.size() && cases.size() >= 6, "every expected case was compared");
  ok(seven_apart <= 3, "the seven passes and the three are at most 3 of 255 apart (" + std::to_string(seven_apart) + ")");
  for (const auto& ns : all_stats) {
    const Stats& S = ns.second;
    ok(S.max_plain <= 2, ns.first + ": non-bloom max " + std::to_string(S.max_plain) + " > 2");
    ok(S.mean_plain() <= 0.08, ns.first + ": non-bloom mean " + std::to_string(S.mean_plain()) + " > 0.08");
    ok(S.max_bloom <= 4, ns.first + ": bloom max " + std::to_string(S.max_bloom) + " > 4");
    ok(S.mean_bloom() <= 0.75, ns.first + ": bloom mean " + std::to_string(S.mean_bloom()) + " > 0.75");
  }

  // ---- (b) FX off, byte-exact ----
  std::printf("-- (b) FX off byte-exact vs the C++ LUT expansion, level 30 + light plane\n");
  std::vector<uint8_t> raw_fb;
  ok(load_frame(repo, "home_night_raw", raw_fb), "load home_night_raw");
  const int soft = kDefaultPreset;
  rig.set_look(soft);
  for (int s = 2; s <= 4; ++s) {
    DrawState st;
    st.level = 30; st.plane = true; st.s = s; st.fx = false;
    std::vector<uint8_t> got;
    ok(render_composite(rig, st, raw_fb.data(), rig.plane, got), "FX off render s=" + std::to_string(s));
    const std::vector<uint8_t> want = flat_rgb(rig.pal, soft, 30, true, rig.plane, raw_fb, s);
    size_t diff = 0;
    for (size_t p = 0; p < want.size() / 3; ++p)
      for (int ch = 0; ch < 3; ++ch) if (got[p * 4 + ch] != want[p * 3 + ch]) ++diff;
    std::printf("fx off s=%d: %zu differing bytes of %zu\n", s, diff, want.size());
    ok(diff == 0, "FX off s=" + std::to_string(s) + " is byte-exact");
  }

  // ---- (c) the Calm flash gain ----
  std::printf("-- (c) gain 0.64: |out - round(out1 * 0.8)| <= 1\n");
  {
    std::vector<uint8_t> hn;
    ok(load_frame(repo, "home_night", hn), "load home_night");
    for (int fx = 0; fx < 2; ++fx) {
      DrawState st;
      st.level = fx ? 100 : 30; st.plane = !fx; st.s = 3; st.fx = fx != 0;
      const uint8_t* fbp = fx ? hn.data() : raw_fb.data();
      std::vector<uint8_t> one, calm;
      ok(render_composite(rig, st, fbp, st.plane ? rig.plane : nullptr, one), "gain 1 render");
      st.gain = 0.64;
      ok(render_composite(rig, st, fbp, st.plane ? rig.plane : nullptr, calm), "gain 0.64 render");
      int worst = 0, changed = 0;
      for (size_t p = 0; p < one.size() / 4; ++p)
        for (int ch = 0; ch < 3; ++ch) {
          const int want = int(std::floor(one[p * 4 + ch] * 0.8 + 0.5));
          worst = std::max(worst, std::abs(int(calm[p * 4 + ch]) - want));
          if (calm[p * 4 + ch] != one[p * 4 + ch]) ++changed;
        }
      std::printf("gain fx=%d: worst |out - round(out1*0.8)| = %d, %d bytes changed by the gain\n", fx, worst, changed);
      ok(worst <= 1, std::string("gain 0.64 fx=") + (fx ? "on" : "off") + " within 1 of round(out1*sqrt(g))");
      ok(changed > 1000, "the gain actually dims the picture");
    }
  }

  // ---- (d) the window ----
  std::printf("-- (d) present(): the window\n");
  struct W { const char* name; ember::shell::Border b; int w, h; };
  const W wins[] = {{"handheld 640x480", ember::shell::Border::Handheld, 640, 480},
                    {"handheld 720x720", ember::shell::Border::Handheld, 720, 720},
                    {"full 1080x1920", ember::shell::Border::Full, 1080, 1920}};
  std::vector<uint8_t> hn;
  ok(load_frame(repo, "home_night", hn), "load home_night");
  for (const W& wc : wins) {
    const ember::shell::ShellLayout L = ember::shell::layout_shell(wc.b, wc.w, wc.h, false);
    const int s = L.screen.w / kW;
    std::printf("%s: screen %d,%d %dx%d (s=%d)\n", wc.name, L.screen.x, L.screen.y, L.screen.w, L.screen.h, s);
    ok(s >= 1 && L.screen.w == kW * s && L.screen.h == kH * s, std::string(wc.name) + ": the screen rect is an integer scale");
    if (!(s >= 1 && L.screen.w == kW * s && L.screen.h == kH * s)) continue;
    std::vector<uint32_t> border(size_t(wc.w) * wc.h, 0u);
    ember::shell::Canvas cv = ember::shell::make_canvas(border.data(), wc.w, wc.h);
    ember::shell::State st0;
    ember::shell::draw_border(L, ember::shell::spec::kPaletteDark, st0, cv);
    Win win;
    ok(win.make(rig.g, wc.w, wc.h), std::string(wc.name) + ": window FBO");

    // FX off: the window is compose_window's, byte for byte.
    {
      DrawState st;
      st.level = 30; st.plane = true; st.s = s; st.fx = false;
      rig.dg.draw(st, raw_fb.data(), rig.plane);
      const std::vector<uint8_t> flat = flat_rgb(rig.pal, soft, 30, true, rig.plane, raw_fb, 1);
      std::vector<uint32_t> screen(size_t(kW) * kH);
      for (size_t p = 0; p < screen.size(); ++p)
        screen[p] = 0xFF000000u | (uint32_t(flat[p * 3 + 2]) << 16) | (uint32_t(flat[p * 3 + 1]) << 8) | flat[p * 3];
      std::vector<uint8_t> want(size_t(wc.w) * wc.h * 3), got;
      ember::shell::compose_window(L, border.data(), screen.data(), wc.w, wc.h, want.data());
      ok(rig.dg.set_border(border.data(), wc.w, wc.h), std::string(wc.name) + ": set_border");
      rig.dg.present(win.fbo, wc.w, wc.h, L.screen.x, L.screen.y, L.screen.w, L.screen.h, true);
      ok(rig.dg.read_pixels(win.fbo, 0, 0, wc.w, wc.h, got), std::string(wc.name) + ": readback");
      size_t diff = 0;
      for (size_t p = 0; p < want.size() / 3 && got.size() == want.size() / 3 * 4; ++p)
        for (int ch = 0; ch < 3; ++ch) if (got[p * 4 + ch] != want[p * 3 + ch]) ++diff;
      std::printf("%s FX off vs compose_window: %zu differing bytes\n", wc.name, diff);
      ok(diff == 0 && !got.empty(), std::string(wc.name) + ": FX off window == compose_window");
    }

    // FX on: the CPU border outside the screen rect, the composite inside.
    {
      DrawState st;
      st.level = 100; st.s = s; st.fx = true;
      rig.set_look(soft);
      std::vector<uint8_t> comp;
      ok(render_composite(rig, st, hn.data(), nullptr, comp), std::string(wc.name) + ": composite");
      ok(rig.dg.set_border(border.data(), wc.w, wc.h), std::string(wc.name) + ": set_border");
      rig.dg.present(win.fbo, wc.w, wc.h, L.screen.x, L.screen.y, L.screen.w, L.screen.h, true);
      std::vector<uint8_t> got;
      ok(rig.dg.read_pixels(win.fbo, 0, 0, wc.w, wc.h, got), std::string(wc.name) + ": readback");
      // The picture is drawn in its place in the window, not copied there: at another place the tile corners' values may be interpolated
      // to another last bit, so a few pixels may differ by 1 from the bare window's.
      size_t out_diff = 0, in_diff = 0, in_n = 0;
      int in_max = 0;
      for (int y = 0; y < wc.h && !got.empty() && !comp.empty(); ++y)
        for (int x = 0; x < wc.w; ++x) {
          const size_t p = size_t(y) * wc.w + x;
          const bool inside = x >= L.screen.x && x < L.screen.x + L.screen.w && y >= L.screen.y && y < L.screen.y + L.screen.h;
          const uint8_t* g = &got[p * 4];
          if (inside) {
            const uint8_t* c = &comp[(size_t(y - L.screen.y) * L.screen.w + (x - L.screen.x)) * 4];
            ++in_n;
            if (g[0] != c[0] || g[1] != c[1] || g[2] != c[2]) ++in_diff;
            for (int ch = 0; ch < 3; ++ch) in_max = std::max(in_max, std::abs(int(g[ch]) - int(c[ch])));
          } else {
            const uint32_t b = border[p];
            if (g[0] != (b & 0xFF) || g[1] != ((b >> 8) & 0xFF) || g[2] != ((b >> 16) & 0xFF)) ++out_diff;
          }
        }
      std::printf("%s FX on: %zu border px differ outside, %zu of %zu px differ inside, by at most %d\n", wc.name, out_diff, in_diff, in_n, in_max);
      ok(out_diff == 0 && in_max <= 1 && in_diff * 1000 <= in_n && in_n > 0, std::string(wc.name) + ": FX on window = CPU border outside + the picture inside (0.1% of its pixels may differ by 1)");
    }

    // update_border_rect on the controls band after a pressed-state change equals a full upload (full layout only).
    if (L.mode == ember::shell::Mode::Full) {
      const ember::shell::IRect& cb = L.controls;
      ember::shell::State st1;
      st1.pressed_bits = 1 << 4;   // A pressed
      std::vector<uint32_t> border2(size_t(wc.w) * wc.h, 0u);
      ember::shell::Canvas cv2 = ember::shell::make_canvas(border2.data(), wc.w, wc.h);
      ember::shell::draw_border(L, ember::shell::spec::kPaletteDark, st1, cv2);
      size_t changed = 0, outside = 0;
      for (int y = 0; y < wc.h; ++y)
        for (int x = 0; x < wc.w; ++x)
          if (border[size_t(y) * wc.w + x] != border2[size_t(y) * wc.w + x]) {
            ++changed;
            if (x < cb.x0 || x >= cb.x1 || y < cb.y0 || y >= cb.y1) ++outside;
          }
      std::printf("%s pressed A: %zu border px changed, %zu outside the controls band %d,%d-%d,%d\n", wc.name, changed, outside, cb.x0, cb.y0, cb.x1, cb.y1);
      ok(changed > 0 && outside == 0, std::string(wc.name) + ": a pressed-state change stays inside L.controls");
      ok(rig.dg.set_border(border.data(), wc.w, wc.h), "set_border (old)");
      ok(rig.dg.update_border_rect(border2.data(), wc.w, cb.x0, cb.y0, cb.x1, cb.y1), "update_border_rect");
      rig.dg.present(win.fbo, wc.w, wc.h, L.screen.x, L.screen.y, L.screen.w, L.screen.h, true);
      std::vector<uint8_t> part, full;
      ok(rig.dg.read_pixels(win.fbo, 0, 0, wc.w, wc.h, part), "readback (partial)");
      ok(rig.dg.set_border(border2.data(), wc.w, wc.h), "set_border (new)");
      rig.dg.present(win.fbo, wc.w, wc.h, L.screen.x, L.screen.y, L.screen.w, L.screen.h, true);
      ok(rig.dg.read_pixels(win.fbo, 0, 0, wc.w, wc.h, full), "readback (full)");
      ok(!part.empty() && part == full, std::string(wc.name) + ": update_border_rect == a full border upload");
    }
    win.destroy();
  }

  // ---- (e) a picture that a shader drew: draw_gpu() ----
  std::printf("-- (e) draw_gpu(): the picture drawn by a shader into two textures equals the same picture uploaded\n");
  {
    gl::Gles2& g = rig.g;
    // index = (x + 2y) mod 16, level = (3x + y) mod 128, or 255 (ambient) above 100; FBO row 0 is the picture's top row
    std::vector<uint8_t> fb(size_t(kW) * kH), lp(fb.size());
    for (int y = 0; y < kH; ++y)
      for (int x = 0; x < kW; ++x) {
        const int l = (3 * x + y) % 128;
        fb[size_t(y) * kW + x] = uint8_t((x + 2 * y) % 16);
        lp[size_t(y) * kW + x] = uint8_t(l > 100 ? 255 : l);
      }
    const std::string src = std::string(glsl::kHEAD) + "uniform float u_which; void main() { vec2 p = floor(gl_FragCoord.xy); float l = mod(3.0 * p.x + p.y, 128.0);"
                            " gl_FragColor = vec4((u_which < 0.5 ? mod(p.x + 2.0 * p.y, 16.0) : l > 100.5 ? 255.0 : l) / 255.0, 0.0, 0.0, 1.0); }";
    const unsigned prog = g.CreateProgram();
    for (int i = 0; i < 2; ++i) {
      const unsigned sh = g.CreateShader(i ? gl::FRAGMENT_SHADER : gl::VERTEX_SHADER);
      const char* p = i ? src.c_str() : glsl::kVS;
      g.ShaderSource(sh, 1, &p, nullptr);
      g.CompileShader(sh);
      g.AttachShader(prog, sh);
      g.DeleteShader(sh);
    }
    g.BindAttribLocation(prog, 0, "a_pos");
    g.LinkProgram(prog);
    gl::GLint linked = 0;
    g.GetProgramiv(prog, gl::LINK_STATUS, &linked);
    ok(linked != 0, "the test's shader links");
    Win idx, lvl, win;
    ok(idx.make(g, kW, kH) && lvl.make(g, kW, kH) && win.make(g, 640, 576), "the picture's two textures and a window");
    unsigned vb = 0;
    const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    g.GenBuffers(1, &vb);
    auto make_picture = [&]() {
      g.BindBuffer(gl::ARRAY_BUFFER, vb);
      g.BufferData(gl::ARRAY_BUFFER, sizeof quad, quad, gl::STATIC_DRAW);
      g.EnableVertexAttribArray(0);
      g.VertexAttribPointer(0, 2, gl::FLOAT, 0, 0, nullptr);
      g.UseProgram(prog);
      for (Win* w : {&idx, &lvl}) {
        g.Uniform1f(g.GetUniformLocation(prog, "u_which"), w == &lvl ? 1.0f : 0.0f);
        g.BindFramebuffer(gl::FRAMEBUFFER, w->fbo);
        g.Viewport(0, 0, kW, kH);
        g.DrawArrays(gl::TRIANGLE_STRIP, 0, 4);
      }
    };
    rig.dg.clear_border();
    int pictures = 0;
    for (int way = 0; way < 2; ++way)                         // the passes, then the halo (and the cells of an uploaded picture) in one compute dispatch
    for (int look : {soft, 2, kLookOff})
      for (int plane = 0; plane < 2; ++plane) {
        rig.dg.set_halo_compute(way == 1);
        if (!rig.dg.halo_compute_on() && way == 1) continue;
        ++pictures;
        rig.set_look(look);
        DrawState st;
        st.level = 85; st.s = 4; st.fx = look != kLookOff; st.plane = plane != 0;
        std::vector<uint8_t> want, got, dark;
        const bool was_cpu = rig.dg.halo_cpu();
        rig.dg.set_halo_cpu(false);                           // the two ways of the passes only: the processor's halo has its own check in (a)
        rig.dg.draw(st, fb.data(), plane ? lp.data() : nullptr);
        rig.dg.set_halo_cpu(was_cpu);
        rig.dg.present(win.fbo, 640, 576, 0, 0, 640, 576, true);
        ok(rig.dg.read_pixels(win.fbo, 0, 0, 640, 576, want), "readback (uploaded)");
        make_picture();                                       // straight before draw_gpu(), as a cart's shader would
        rig.dg.draw_gpu(st, idx.tex, plane ? lvl.tex : 0, true);
        rig.dg.present(win.fbo, 640, 576, 0, 0, 640, 576, true);
        ok(rig.dg.read_pixels(win.fbo, 0, 0, 640, 576, got), "readback (from the GPU)");
        const std::string what = std::string("draw_gpu ") + look_name(look) + (plane ? " + light plane" : "") + (way ? " (dispatch)" : "");
        ok(!want.empty() && want == got, what + " equals draw() of the same picture, byte for byte");
        rig.dg.draw_gpu(st, idx.tex, plane ? lvl.tex : 0, false);
        rig.dg.present(win.fbo, 640, 576, 0, 0, 640, 576, true);
        ok(rig.dg.read_pixels(win.fbo, 0, 0, 640, 576, dark) && (dark == want) == !st.fx, what + ": glows = false leaves the halo out");
      }
    rig.dg.set_halo_compute(false);
    std::printf("%d pictures compared\n", pictures);
    for (Win* w : {&idx, &lvl, &win}) w->destroy();
    g.DeleteProgram(prog);
    g.DeleteBuffers(1, &vb);
  }

  // ---- (f) the halo in one compute dispatch ----
  std::printf("-- (f) the halo in one compute dispatch against the passes: every expected frame, three looks, two levels, with and without the light plane, Calm\n");
  {
    rig.dg.set_halo_compute(true);
    // a context that has compute shaders must take the dispatch: one that builds it and then finds it apart from its passes would otherwise pass every check below unseen
    ok(!rig.dg.halo_compute_refused(), "the context has compute shaders and the dispatch is kept (the comparison at the start found it " + std::to_string(rig.dg.halo_compute_apart()) + " of 255 apart)");
    const bool was_cpu = rig.dg.halo_cpu();
    rig.dg.set_halo_cpu(false);
    rig.set_look(soft);
    std::vector<std::string> frames;
    for (size_t ci = 0; ci < cases.size(); ++ci) { const std::string f = cases.at(ci).at("frame").s; if (std::find(frames.begin(), frames.end(), f) == frames.end()) frames.push_back(f); }
    long pictures = 0, off1 = 0, bytes = 0, dispatches = 0, lit = 0;
    int worst = 0;
    auto passes_now = [] { return gl::g_counts.draws; };
    for (const std::string& f : frames)
      for (int look = 0; look < kPresetCount; ++look)
        for (int k = 0; k < 7; ++k) {
          std::vector<uint8_t> fb, a, b, dark;
          if (!load_frame(repo, f, fb)) { ok(false, "load " + f); continue; }
          rig.set_look(look);
          DrawState st;
          st.s = k == 5 ? 3 : 4; st.fx = k != 6; st.level = k & 1 ? 30 : 100; st.plane = k >= 2; st.glow = k == 4 ? 0.5 : 1;
          rig.dg.set_halo_compute(false);
          const long long d0 = passes_now();
          ok(render_composite(rig, st, fb.data(), st.plane ? rig.plane : nullptr, a), "readback (passes)");
          const long long d1 = passes_now();
          rig.dg.set_halo_compute(true);
          ok(render_composite(rig, st, fb.data(), st.plane ? rig.plane : nullptr, b), "readback (dispatch)");
          const long long d2 = passes_now();
          if (!rig.dg.halo_compute_on()) continue;
          ++pictures;
          int w = 0;
          for (size_t i = 0; i < a.size() && a.size() == b.size(); ++i) { const int d = std::abs(int(a[i]) - int(b[i])); w = std::max(w, d); off1 += d != 0; }
          bytes += long(a.size());
          worst = std::max(worst, w);
          if (!st.fx) ok(w == 0 && d2 - d1 == 2, f + ": with the look off the dispatch makes the same cells, byte for byte");
          ok(!a.empty() && a.size() == b.size() && w <= 3, f + " " + kPresets[look].name + " #" + std::to_string(k) + ": the dispatch is at most 3 beside the passes (" + std::to_string(w) + ")");
          if (d1 - d0 > 2) { ++lit; dispatches += d2 - d1 == 2; }   // (the passes drew a halo: the other way took one dispatch and the window)
        }
    if (rig.dg.halo_compute_on()) {
      std::printf("%ld pictures (%ld with a halo), %ld of %ld bytes differ, by at most %d\n", pictures, lit, off1, bytes, worst);
      ok(lit > 20 && dispatches == lit, "every picture with a halo took one dispatch and one pass");
      ok(off1 * 25 <= bytes, "at most one byte in 25 differs at all");   // (llvmpipe rounds what LINEAR gives to 8 bits, the dispatch does not: (a) shows it nearer to the reference)
      // the start's comparison sees a dispatch that draws something else (one weight of nine 20 percent too small), and the passes stay
      DisplayGl wrong, right;
      std::string e2;
      wrong.test_halo_fault(true);
      wrong.set_halo_compute(true);   // wished before init, made by it
      right.set_halo_compute(true);
      {   // a comparison in a display that has a look already (a context made again): the look's own table is back after it, when the passes stay. (soft: its blurs are not the strongest look's)
        std::vector<uint8_t> fb1, plain, after;
        Rig r1;
        r1.g = rig.g;
        std::memcpy(r1.pal, rig.pal, 64);
        ok(load_frame(repo, cases.at(0).at("frame").s, fb1) && r1.dg.init(r1.g, e2), "a display for the comparison with a look");
        r1.dg.set_halo_cpu(false);
        r1.dg.set_palette(r1.pal);
        int soft_look = 0;
        parse_look("soft", soft_look);
        r1.set_look(soft_look);
        DrawState s1;
        s1.s = 4;
        const bool p0 = render_composite(r1, s1, fb1.data(), nullptr, plain);
        r1.dg.test_halo_fault(true);
        r1.dg.set_halo_compute(true);
        const bool p1 = render_composite(r1, s1, fb1.data(), nullptr, after);
        ok(p0 && p1 && r1.dg.halo_compute_refused() && plain == after, "after a comparison that kept the passes they draw the look as before, byte for byte");
        r1.dg.destroy();
      }
      ok(wrong.init(rig.g, e2) && !wrong.halo_compute_on() && wrong.halo_compute_refused() && wrong.halo_compute_apart() > 4, "a dispatch with a wrong weight is found out at the start");
      ok(right.init(rig.g, e2) && right.halo_compute_on() && !right.halo_compute_refused() && right.halo_compute_apart() >= 0 && right.halo_compute_apart() <= 4, "the right one is kept");
      wrong.destroy();
      right.destroy();
#if defined(__unix__) || defined(__APPLE__)
      // a chip that finds its way by itself (display_way_test has the mishaps): the first start's own calls on a real context, with a clock that counts draw calls, and the next start by its note
      {
        const std::string dir = tidy::mk("ember_halo_gl");
        for (int start = 0; start < 2; ++start) {
          DisplayGl dg;
          std::string e3;
          dg.test_halo_clock([](bool) { return double(gl::g_counts.draws); });
          const long long d0 = gl::g_counts.draws;
          WayWish w;
          w.mode = WayWish::Learn; w.most = Way::Dispatch; w.dir = dir;
          dg.set_way(w);
          ok(dg.init(rig.g, e3) && dg.way() == Way::Dispatch && dg.way_why().find("of 255 from the seven") != std::string::npos, std::string(start ? "the next start takes it" : "a chip that learns takes the dispatch") + ": " + dg.way_why());
          std::printf("%s\n", dg.way_why().c_str());
          ok(rig.g.GetError() == gl::NO_ERROR_ && (gl::g_counts.draws == d0) == (start == 1), start ? "without a draw" : "after both ways were drawn, without a GL error");
          dg.destroy();
        }
        tidy::done(0);
      }
#endif
    } else {
      std::printf("this context has no compute shaders: the passes were kept\n");
    }
    rig.dg.set_halo_compute(false);
    rig.dg.set_halo_cpu(was_cpu);
  }

  // ---- (h) a game that runs: only the rows of a picture that changed are sent, in two copies that take turns ----
  std::printf("-- (h) a film of pictures, each from the rows that changed, against the same picture drawn by a display that has seen nothing\n");
  {
    const bool was_cpu = rig.dg.halo_cpu();
    rig.dg.set_halo_cpu(false);
    std::vector<uint8_t> fb, lp(rig.plane, rig.plane + kW * kH), a, b, c, before;
    ok(load_frame(repo, cases.at(0).at("frame").s, fb), "load the film's first picture");
    uint32_t r = 7;
    auto next = [&r](uint32_t n) { r = r * 1664525u + 1013904223u; return (r >> 12) % n; };
    long long sent = 0, whole = 0;
    int films = 0, wrong = 0, worst = 0, stale = 0;
    rig.set_look(soft);
    for (int i = 0; i < 40; ++i) {
      const bool colours = next(2) == 0;
      const int y0 = int(next(kH)), h = 1 + int(next(i % 5 ? 6 : 60)), x0 = int(next(kW - 20));
      for (int y = y0; i && i % 7 && y < std::min(kH, y0 + h); ++y) for (int x = x0; x < x0 + 20; ++x) (colours ? fb : lp)[size_t(y * kW + x)] = uint8_t(colours ? 8 + next(8) : next(101));   // (every seventh is the one before)
      DrawState st;
      st.s = 4; st.level = i > 30 ? 60 : 100; st.plane = i % 20 <= 12;     // (the light plane goes and comes back)
      const uint8_t* pl = st.plane ? lp.data() : nullptr;
      Rig fresh;
      fresh.g = rig.g;
      std::string e2;
      ok(fresh.dg.init(fresh.g, e2), "a fresh display: " + e2);
      fresh.dg.set_halo_cpu(false);
      fresh.dg.set_palette(rig.pal);
      fresh.set_look(soft);
      ok(render_composite(fresh, st, fb.data(), pl, a), "film: readback (fresh)");
      fresh.dg.destroy();
      const long long b0 = gl::g_counts.bytes;
      rig.dg.set_halo_compute(false);
      ok(render_composite(rig, st, fb.data(), pl, b), "film: readback (passes)");
      if (i > 1) { sent += gl::g_counts.bytes - b0; whole += kW * kH * (st.plane ? 2 : 1); }
      rig.dg.set_halo_compute(true);
      ok(!rig.dg.halo_compute_on() || render_composite(rig, st, fb.data(), pl, c), "film: readback (dispatch)");
      wrong += a != b;
      for (size_t k = 0; rig.dg.halo_compute_on() && k < a.size(); ++k) worst = std::max(worst, std::abs(int(a[k]) - int(c[k])));
      stale += !before.empty() && before != a;
      before = b;
      ++films;
    }
    rig.dg.set_halo_compute(false);
    rig.dg.set_halo_cpu(was_cpu);
    std::printf("%d pictures, %d not the same byte for byte, the dispatch at most %d beside, %lld of %lld bytes sent\n", films, wrong, worst, sent, whole);
    ok(wrong == 0, "a picture made of the rows that changed is the picture");
    ok(worst <= 3, "and by the dispatch, too");
    ok(stale > films / 2, "control: a picture that had stayed what it was would be seen (" + std::to_string(stale) + " of " + std::to_string(films) + ")");
    ok(sent * 2 < whole, "fewer than half of the bytes are sent");
  }

  // ---- (g) the chip is told to begin (begin_now) and asked for its rest (begun_done) ----
  std::printf("-- (g) begin_now() and begun_done(): a big picture, asked at once and with a wait\n");
  if (rig.g.can_fence()) {
    ok(rig.dg.begun_done() && rig.dg.begun_done(0.5), "nothing was begun: through");
    rig.set_look(2);
    rig.dg.clear_border();
    Win win;
    DrawState st;
    st.level = 85; st.s = 12; st.fx = true;
    ok(win.make(rig.g, kW * st.s, kH * st.s), "a window of 1920 x 1728");
    std::vector<uint8_t> fb(size_t(kW) * kH);
    int through = 0, at_once = 0;
    for (int i = 0; i < 16; ++i) {
      for (size_t p = 0; p < fb.size(); ++p) fb[p] = uint8_t((p % kW + p / kW * 3 + size_t(i)) & 15);
      rig.dg.draw(st, fb.data(), nullptr);
      rig.dg.present(win.fbo, win.w, win.h, 0, 0, win.w, win.h, true);
      ok(rig.dg.begin_now(), "begin_now");
      if (i & 1) through += rig.dg.begun_done(10.0) ? 1 : 0;   // waits for the chip
      else at_once += rig.dg.begun_done() ? 1 : 0;             // asks once
      ok(rig.dg.begun_done(), "asked again: nothing is left begun");
    }
    std::printf("asked at once the chip was through with %d of 8 pictures, with a wait with %d of 8\n", at_once, through);
    ok(through == 8, "with a wait the chip is through with every picture");
    if (at_once == 8) std::printf("note: this chip was through at once every time, so the wait had nothing to wait for here\n");
    std::vector<uint8_t> px;
    ok(rig.dg.read_pixels(win.fbo, 0, 0, 4, 4, px), "the window reads back after it");
    win.destroy();
  } else {
    std::printf("this context has no sync objects\n");
  }

  ok(rig.g.GetError() == gl::NO_ERROR_, "no GL error left at the end");
  std::printf("%d checks, %d failed\n", g_checks, g_fails);
  if (g_fails) {
    std::printf("pocket_display_gl_test: FAIL\n");
    return 1;
  }
  std::printf("pocket_display_gl_test: PASS\n");
  return 0;
}

// ---- --compare-window: the end-to-end check of the real binary (console/linux/test_display_gl.sh) ----------------------------------
// W.ppm is what `ember_pocket_native --dump-window-ppm` wrote through SDL + DisplayGl; S.bin is its --dump-screen-state (the final
// indices, light plane, palette, look, ladder level, Calm flag, gain and shown level). Rebuild the window here: the CPU border
// (shell::draw_border, no pressed buttons, hints on) plus DisplayGl on the DUMPED state with the DUMPED look, ladder level, Calm and
// gain (never an assumed full bloom: the ladder runs on wall-clock time and may demote on a slow rasteriser). The same llvmpipe
// should give the same bytes: a max difference of 1 passes with a note, anything else fails. Optionally (--outside-of REF.ppm) the
// pixels outside the screen rect must equal that image (the headless CPU window of the same cart and size). --fit lays the shell out
// as the binary's --fit does (aspect-preserving rect, composite at the largest whole scale, presented LINEAR).
static bool read_ppm(const std::string& path, int& w, int& h, std::vector<uint8_t>& rgb) {
  std::vector<uint8_t> raw;
  if (!read_file(path, raw)) return false;
  int pos = 0, vals[3] = {0, 0, 0}, got = 0;
  if (raw.size() < 2 || raw[0] != 'P' || raw[1] != '6') return false;
  pos = 2;
  while (got < 3 && pos < int(raw.size())) {
    while (pos < int(raw.size()) && std::isspace(raw[pos])) ++pos;
    int v = 0;
    bool any = false;
    while (pos < int(raw.size()) && raw[pos] >= '0' && raw[pos] <= '9') { v = v * 10 + (raw[pos] - '0'); ++pos; any = true; }
    if (!any) return false;
    vals[got++] = v;
  }
  if (got < 3) return false;
  ++pos;   // the single whitespace after maxval
  w = vals[0]; h = vals[1];
  if (vals[2] != 255 || raw.size() != size_t(pos) + size_t(w) * h * 3) return false;
  rgb.assign(raw.begin() + pos, raw.end());
  return true;
}

// --status on|off, --status-root DIR, --status-title T: the window of a binary run with the handheld status bar (plan_STATUS_BAR.md): the
// bar's row is drawn from the fake root's readings, exactly as the binary does. Off by default, so every existing case is unchanged.
static bool g_status = false;
static std::string g_status_root, g_status_title;

static int compare_window(Egl& egl, const std::string& ppm_path, const std::string& state_path, const std::string& border_name, int W,
                          int H, const std::string& outside_path, bool fit) {
  Rig rig;
  std::string err, missing;
  if (!rig.g.load(egl_loader, &egl, missing)) return no_gl("GLES2 entry points missing: " + missing);
  {   // the way the program takes on this driver
    auto str = [&](unsigned n) { const gl::GLubyte* v = rig.g.GetString(n); return std::string(v ? (const char*)v : ""); };
    rig.dg.set_way(way_wish(std::getenv("EMBER_HALO"), nullptr, str(gl::RENDERER), str(gl::VERSION)));
  }
  if (!rig.dg.init(rig.g, err)) { std::printf("compare-window: FAIL: DisplayGl::init: %s\n", err.c_str()); rig.dg.destroy(); return 1; }
  struct Cleanup { DisplayGl& d; ~Cleanup() { d.destroy(); } } cleanup{rig.dg};

  int pw = 0, ph = 0;
  std::vector<uint8_t> got_rgb, st;
  if (!read_ppm(ppm_path, pw, ph, got_rgb)) { std::printf("compare-window: FAIL: cannot read %s\n", ppm_path.c_str()); return 1; }
  if (pw != W || ph != H) { std::printf("compare-window: FAIL: %s is %dx%d, want %dx%d\n", ppm_path.c_str(), pw, ph, W, H); return 1; }
  if (!read_file(state_path, st) || st.size() != size_t(4 + 1 + 1 + 1 + 1 + 4 + 1 + 1 + 23040 + 23040 + 64) || std::memcmp(st.data(), "EPSS", 4) != 0 ||
      st[4] != 1) {
    std::printf("compare-window: FAIL: %s is not a version 1 EPSS state\n", state_path.c_str());
    return 1;
  }
  const int look = int(st[5]) - 1;   // 0 = off
  const int ladder = st[6];
  const bool calm = st[7] != 0;
  float gain;
  std::memcpy(&gain, &st[8], 4);
  const int shown = st[12];
  const bool plane_on = st[13] != 0;
  const uint8_t* fb = &st[14];
  const uint8_t* plane = &st[14 + 23040];
  const uint8_t* pal = &st[14 + 2 * 23040];
  std::printf("state: look=%s ladder=%d calm=%d gain=%g shown=%d plane=%d\n", look_name(look), ladder, calm ? 1 : 0, double(gain), shown,
              plane_on ? 1 : 0);

  const ember::shell::Border border = border_name == "full" ? ember::shell::Border::Full : ember::shell::Border::Handheld;
  const ember::shell::ShellLayout L = ember::shell::layout_shell(border, W, H, fit, g_status);
  const int sw = L.screen.w, sh_ = L.screen.h;
  const bool nearest = sw >= kW && sw % kW == 0 && sh_ == (sw / kW) * kH;
  const int s = nearest ? sw / kW : std::max(1, std::min(sw / kW, sh_ / kH));
  std::vector<uint32_t> border_px(size_t(W) * H, 0u);
  if (L.mode != ember::shell::Mode::Bare) {
    ember::shell::Canvas cv = ember::shell::make_canvas(border_px.data(), W, H);
    ember::shell::State st0;
    ember::shell::draw_border(L, ember::shell::spec::kPaletteDark, st0, cv);
    if (L.bar) {
      ember::shell::bar::Readings rd;
      if (!g_status_root.empty()) { ember::pocket::StatusSampler sampler(g_status_root, false); rd = sampler.poll(0, 0, true); }
      ember::shell::bar::render_row(L, ember::shell::spec::kPaletteDark, rd, g_status_title.c_str(), cv, false);
    }
  }
  rig.dg.set_palette(pal);
  rig.dg.set_look(effective_preset(preset_for_look(look), ladder), 0);
  DrawState ds;
  ds.level = shown; ds.plane = plane_on; ds.s = s; ds.fx = look != kLookOff; ds.glow = calm ? 0.5 : 1.0; ds.gain = double(gain);
  rig.dg.draw(ds, fb, plane_on ? plane : nullptr);
  if (L.mode != ember::shell::Mode::Bare && !rig.dg.set_border(border_px.data(), W, H)) { std::printf("compare-window: FAIL: set_border\n"); return 1; }
  Win win;
  if (!win.make(rig.g, W, H)) { std::printf("compare-window: FAIL: window FBO\n"); return 1; }
  rig.dg.present(win.fbo, W, H, L.screen.x, L.screen.y, sw, sh_, nearest);
  std::vector<uint8_t> want;
  const bool read_ok = rig.dg.read_pixels(win.fbo, 0, 0, W, H, want);
  win.destroy();
  if (!read_ok) { std::printf("compare-window: FAIL: readback\n"); return 1; }

  int maxd = 0;
  size_t ndiff = 0;
  for (size_t p = 0; p < size_t(W) * H; ++p)
    for (int ch = 0; ch < 3; ++ch) {
      const int d = std::abs(int(want[p * 4 + ch]) - int(got_rgb[p * 3 + ch]));
      if (d) ++ndiff;
      maxd = std::max(maxd, d);
    }
  std::printf("compare-window: %zu of %zu bytes differ, max |d| = %d\n", ndiff, size_t(W) * H * 3, maxd);
  bool good = maxd <= 1;
  if (maxd == 1) std::printf("compare-window: NOTE: the two GL contexts differ by 1 in %zu bytes (accepted)\n", ndiff);

  if (!outside_path.empty()) {
    int ow = 0, oh = 0;
    std::vector<uint8_t> ref;
    if (!read_ppm(outside_path, ow, oh, ref) || ow != W || oh != H) {
      std::printf("compare-window: FAIL: cannot read a %dx%d reference %s\n", W, H, outside_path.c_str());
      return 1;
    }
    size_t out_n = 0, out_diff = 0;
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) {
        if (x >= L.screen.x && x < L.screen.x + sw && y >= L.screen.y && y < L.screen.y + sh_) continue;
        ++out_n;
        const size_t p = size_t(y) * W + x;
        if (std::memcmp(&got_rgb[p * 3], &ref[p * 3], 3) != 0) ++out_diff;
      }
    std::printf("compare-window: %zu of %zu pixels outside the screen rect differ from %s\n", out_diff, out_n, outside_path.c_str());
    if (out_diff != 0 || out_n == 0) good = false;
  }
  std::printf(good ? "compare-window: PASS\n" : "compare-window: FAIL\n");
  return good ? 0 : 1;
}

// The processor's halo is opt-in: with EMBER_HALO unset (or "gpu", or anything but "cpu") a new DisplayGl draws the halo in GPU passes. No GL needed.
static bool check_halo_default() {
  const char* saved = std::getenv("EMBER_HALO");
  const std::string keep = saved ? saved : "";
  const bool had = saved != nullptr;
  bool good = true;
  auto expect = [&](const char* val, bool want) {
    if (val) setenv("EMBER_HALO", val, 1); else unsetenv("EMBER_HALO");
    ember::display::DisplayGl d;
    if (d.halo_cpu() != want) {
      std::fprintf(stderr, "FAIL halo default: EMBER_HALO=%s gives halo_cpu=%d, want %d\n", val ? val : "(unset)", int(d.halo_cpu()), int(want));
      good = false;
    }
  };
  expect(nullptr, false); expect("", false); expect("gpu", false); expect("CPU1", false); expect("cpu", true);
  if (had) setenv("EMBER_HALO", keep.c_str(), 1); else unsetenv("EMBER_HALO");
  return good;
}

int main(int argc, char** argv) {
  std::string repo, exp_dir, cmp_ppm, cmp_state, cmp_border = "handheld", cmp_outside;
  bool cmp_fit = false;
  int cmp_w = 0, cmp_h = 0;
  bool list = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--repo" && i + 1 < argc) repo = argv[++i];
    else if (a == "--expected-dir" && i + 1 < argc) exp_dir = argv[++i];
    else if (a == "--list-egl-devices") list = true;
    else if (a == "--compare-window" && i + 1 < argc) cmp_ppm = argv[++i];
    else if (a == "--state" && i + 1 < argc) cmp_state = argv[++i];
    else if (a == "--border" && i + 1 < argc) cmp_border = argv[++i];
    else if (a == "--width" && i + 1 < argc) cmp_w = std::atoi(argv[++i]);
    else if (a == "--height" && i + 1 < argc) cmp_h = std::atoi(argv[++i]);
    else if (a == "--outside-of" && i + 1 < argc) cmp_outside = argv[++i];
    else if (a == "--fit") cmp_fit = true;
    else if (a == "--status" && i + 1 < argc) g_status = std::string(argv[++i]) == "on";
    else if (a == "--status-root" && i + 1 < argc) g_status_root = argv[++i];
    else if (a == "--status-title" && i + 1 < argc) g_status_title = argv[++i];
    else {
      std::fprintf(stderr, "usage: pocket_display_gl_test --repo ROOT [--expected-dir DIR] [--list-egl-devices]\n"
                           "       pocket_display_gl_test --compare-window W.ppm --state S.bin --border handheld|full --width N --height N [--outside-of REF.ppm] [--fit] [--status on|off --status-root DIR --status-title T]\n");
      return 2;
    }
  }
  setenv("LIBGL_ALWAYS_SOFTWARE", "1", 0);
  setenv("EGL_PLATFORM", "surfaceless", 0);
  if (!check_halo_default()) return 1;
  if (list) return list_devices();
  if (!cmp_ppm.empty()) {
    if (cmp_state.empty() || cmp_w <= 0 || cmp_h <= 0) { std::fprintf(stderr, "--compare-window needs --state, --width and --height\n"); return 2; }
    Egl ce;
    std::string cwhy;
    if (!ce.open(cwhy) || !ce.make_context(cwhy)) return no_gl(cwhy);
    return compare_window(ce, cmp_ppm, cmp_state, cmp_border, cmp_w, cmp_h, cmp_outside, cmp_fit);
  }
  if (repo.empty()) { std::fprintf(stderr, "--repo ROOT is required\n"); return 2; }
  if (exp_dir.empty()) exp_dir = repo + "/console/tests/display_expected";
  Egl egl;
  std::string why;
  if (!egl.open(why) || !egl.make_context(why)) return no_gl(why);   // ~Egl tears the context down on every path
  return run(egl, repo, exp_dir);
}
