#include <array>
// shader_gl_test [--repo ROOT] [--ticks N] [--out DIR] [--cart FILE]... [--bench N]
// The @shader carts of console/tests/shaders drawn two ways and compared (docs/planning/plan_GPU_SHADERS.md 5.4, 7):
//   the CPU way: the core runs each shader function itself (ec_shade_host off, ec_framebuffer is complete);
//   the GPU way: ShaderGl draws the generated GLSL on a real OpenGL ES 3.0 context (EGL surfaceless, Mesa llvmpipe by default,
//   or the machine's GPU when EGL_PLATFORM / LIBGL_ALWAYS_SOFTWARE are not set), and the merged picture is read back.
// Rule of 5.4: colour at most 0.5% of the pixels differ; light at most 0.5% differ by more than 2 steps.
// Exit 77 (ctest SKIP) when no ES 3.0 context can be made; EMBER_REQUIRE_GL=1 turns that into exit 1.
#include <dlfcn.h>

#include <algorithm>
#include <functional>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_far.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"
namespace vox = ember::console::vox;
#include "ember_console.hpp"
#include "display_core.hpp"
#include "display_gl.hpp"
#include "shader_gl.hpp"
#include "shader_text.hpp"

using namespace ember::display;

namespace {

int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
  ++g_checks;
  if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); }
}

typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLContext;
typedef void* EGLSurface;
typedef int EGLint;
typedef unsigned EGLBoolean;
typedef unsigned EGLenum;
enum : int {
  kEglPlatformSurfacelessMesa = 0x31DD, kEglNone = 0x3038, kEglRenderableType = 0x3040, kEglOpenglEs3Bit = 0x0040,
  kEglSurfaceType = 0x3033, kEglPbufferBit = 0x0001, kEglOpenglEsApi = 0x30A0, kEglContextClientVersion = 0x3098,
};

struct Egl {
  void* lib = nullptr;
  void* (*get_proc)(const char*) = nullptr;
  EGLBoolean (*initialize)(EGLDisplay, EGLint*, EGLint*) = nullptr;
  EGLBoolean (*bind_api)(EGLenum) = nullptr;
  EGLBoolean (*choose_config)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) = nullptr;
  EGLContext (*create_context)(EGLDisplay, EGLConfig, EGLContext, const EGLint*) = nullptr;
  EGLBoolean (*make_current)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
  EGLBoolean (*destroy_context)(EGLDisplay, EGLContext) = nullptr;
  EGLBoolean (*terminate)(EGLDisplay) = nullptr;
  EGLBoolean (*release_thread)() = nullptr;
  EGLDisplay (*get_platform_display_ext)(EGLenum, void*, const EGLint*) = nullptr;
  EGLDisplay dpy = nullptr;
  EGLContext ctx = nullptr;
  bool inited = false;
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
    if (!lib) { why = "libEGL.so.1 not found"; return false; }
    get_proc = reinterpret_cast<void* (*)(const char*)>(dlsym(lib, "eglGetProcAddress"));
    if (!get_proc) { why = "eglGetProcAddress missing"; return false; }
#define EGLFN(member, name) member = reinterpret_cast<decltype(member)>(get_proc(name))
    EGLFN(initialize, "eglInitialize"); EGLFN(bind_api, "eglBindAPI"); EGLFN(choose_config, "eglChooseConfig");
    EGLFN(create_context, "eglCreateContext"); EGLFN(make_current, "eglMakeCurrent"); EGLFN(destroy_context, "eglDestroyContext");
    EGLFN(terminate, "eglTerminate"); EGLFN(release_thread, "eglReleaseThread");
    EGLFN(get_platform_display_ext, "eglGetPlatformDisplayEXT");
#undef EGLFN
    if (!initialize || !bind_api || !choose_config || !create_context || !make_current) { why = "libEGL lacks entry points"; return false; }
    return true;
  }
  bool make_context(std::string& why) {
    if (!get_platform_display_ext) { why = "no eglGetPlatformDisplayEXT"; return false; }
    dpy = get_platform_display_ext(kEglPlatformSurfacelessMesa, nullptr, nullptr);
    if (!dpy) { why = "no EGL surfaceless display"; return false; }
    EGLint maj = 0, min = 0;
    if (!initialize(dpy, &maj, &min)) { why = "eglInitialize failed"; dpy = nullptr; return false; }
    inited = true;
    bind_api(kEglOpenglEsApi);
    const EGLint cattr[] = {kEglSurfaceType, kEglPbufferBit, kEglRenderableType, kEglOpenglEs3Bit, kEglNone};
    EGLConfig cfg = nullptr;
    EGLint n = 0;
    if (!choose_config(dpy, cattr, &cfg, 1, &n) || n < 1) { why = "no OpenGL ES 3 EGL config"; return false; }
    const EGLint ctxattr[] = {kEglContextClientVersion, 3, kEglNone};
    ctx = create_context(dpy, cfg, nullptr, ctxattr);
    if (!ctx) { why = "eglCreateContext (ES 3) failed"; return false; }
    if (!make_current(dpy, nullptr, nullptr, ctx)) { why = "eglMakeCurrent failed"; return false; }
    return true;
  }
};

void* egl_loader(const char* name, void* user) { return static_cast<Egl*>(user)->get_proc(name); }

bool read_file(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

double now_ms() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// One frame of the core, both ways. Returns false when the cart did not load.
struct Compared {
  int idx_diff = 0, lvl_big = 0, shades = 0;
  double gpu_ms = 0, cpu_ms = 0;
  std::vector<uint8_t> gpu_idx, gpu_lvl, cpu_idx, cpu_lvl;
};

bool g_no_clear = std::getenv("NOCLEAR") != nullptr;   // for development: the pass with clear blocks left out (glass is a cube with holes again)
bool g_no_boxes = std::getenv("NOBOXES") != nullptr;   // for development: the second pass of vox_see left out
int g_vox_rects = 1;   // the host says it can send parts of a piece (ec_vox_rects); 0: whole pieces, as one of before
int g_vox_budget = 1 << 30;   // bytes of world a frame may upload
std::pair<std::string, std::string> g_glsl_edit;   // tests only: the first text of the generated GLSL is replaced by the second (a control that leaves a wrap out)
void edit_glsl(std::pair<std::string, std::string> e) {   // (the edits are written against the long text)
  static const ember::console::GlslText usual = ember::console::glsl_text_kind();
  g_glsl_edit = std::move(e);
  ember::console::glsl_text_kind() = g_glsl_edit.first.empty() ? usual : ember::console::GlslText::Long;
}
int g_last_vend4 = -1;       // the ready cells of the first call of an endless world in the last draw_gpu (after the plan cut it to the chip's copy)
int g_fuse_mode = 0;          // 0 as the host draws today; 1 drawn unfused (u_fuse 0), window from the display; 2 fused when the frame allows

// the far map of an endless world with an @far function goes up with the world's rows (what the host does with ec_far_*)
void far_fill(ShaderGl& sg, ShaderGl::VoxFrame& vf) {
  if (!ec_far_info(0)) return;
  vf.far_data = ec_far_data(); vf.far_stamp = uint32_t(ec_far_info(1));
  vf.far_n = ec_far_rects(int(sg.far_seen())); vf.far_rects = ec_far_rect_data();
}

// The sun map's rows to the chip, as a host does after the world's plan. Controls: g_sun_skip sends no rows at all; g_sun_old gives every call the numbers of the picture before with the new texture.
bool g_sun_skip = false, g_sun_old = false, g_sun_nohome = false;   // g_sun_nohome: the endless difference of homes (floats 7 and 8) is left out
float g_sun_last[9] = {};
bool g_sun_last_ok = false;
void sun_sync(ShaderGl& sg) {
  if (!sg.sun_has()) ec_sun_resend();
  for (int b = 0; b < 3; ++b) { const int n = ec_sun_rows(b, 1); if (n > 0) { if (!g_sun_skip) sg.sun_upload(b, ec_sun_data(b), ec_sun_rows(b, 0), n); ec_sun_sent(b); } }
}
// Grids a shader fills (plan 10.12): what a host does every frame before the picture's calls: make the grids, draw the tick's fills in order, hand them back.
bool grid_gpu(ShaderGl& sg, std::vector<int>& prog_of, std::string& err) {
  const int ng = ec_shade_grid_count();
  if (ng <= 0) return true;
  int gw[ShaderGl::kMaxGrids] = {}, gh[ShaderGl::kMaxGrids] = {};
  for (int g = 0; g < ng && g < ShaderGl::kMaxGrids; ++g) { gw[g] = ec_shade_grid_info(g, 0); gh[g] = ec_shade_grid_info(g, 1); }
  if (!sg.grid_frame(ec_shade_epoch(), ng, gw, gh, err)) return false;
  const int nf = ec_shade_fill_count();
  for (int f = 0; f < nf; ++f) {
    const int fi = (1 << 20) + f, k = ec_shade_info(fi, 0);
    if (size_t(k) >= prog_of.size()) prog_of.resize(size_t(k) + 1, -2);
    if (prog_of[size_t(k)] == -2) {
      std::vector<std::string> names;
      std::vector<int> kinds;
      const int nu = ec_shader_info(k, 0);
      for (int u = 0; u < nu; ++u) { names.push_back(ec_shader_uniform_name(k, u)); kinds.push_back(ec_shader_uniform_kind(k, u) == 0 ? 0 : 1); }
      std::vector<std::string> anames;
      for (int a = 0; a < ec_shader_array_count(k); ++a) anames.push_back(ec_shader_array_name(k, a));
      const uint64_t h = uint64_t(uint32_t(ec_shader_info(k, 2))) | (uint64_t(uint32_t(ec_shader_info(k, 3))) << 32);
      prog_of[size_t(k)] = sg.add_program(h, std::string(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k))), names, kinds, err, anames);
      if (prog_of[size_t(k)] < 0) return false;
    }
    ShaderGl::CallDesc c;
    c.prog = prog_of[size_t(k)];
    c.frame = ec_shade_info(fi, 7);
    c.uniforms = ec_shade_uniforms(fi); c.n_uniforms = ec_shade_info(fi, 13);
    c.n_arrays = std::min(ec_shader_array_count(k), int(ShaderGl::CallDesc::kMaxArrays));
    for (int a = 0; a < c.n_arrays; ++a) { c.arr_id[a] = ec_shader_array_id(k, a); c.arr_data[a] = ec_shader_array_data(k, a); c.arr_len[a] = ec_shader_array_len(k, a); }
    if (!sg.fill_grid(ec_shader_info(k, 10), c, err)) return false;
  }
  ec_shade_fills_done();
  return true;
}

bool g_ahead = false;   // the walk is handed over before the picture is drawn, as the program does while it waits for the picture before (ShaderGl::see_ahead)
int g_ahead_n = 0;
bool draw_gpu(ShaderGl& sg, std::vector<int>& prog_of, Compared& r, std::string& err, double* compile_ms) {
  const int n = ec_shade_count();
  r.shades = n;
  sg.last_frame(ec_shade_reads_before() != 0, ec_shade_epoch());   // before(): the picture of the tick before is kept when the cart reads it
  if (!grid_gpu(sg, prog_of, err)) return false;
  std::vector<ShaderGl::CallDesc> calls(static_cast<size_t>(n));
  const uint8_t* disp = ec_display();
  bool any_vox = false;
  for (int i = 0; i < n; ++i) any_vox = any_vox || (ec_shader_info(ec_shade_info(i, 0), 1) & 16) != 0;
  if (any_vox) {   // the block world: the core plans, the host carries out
    ec_vox_rects(g_vox_rects);
  const int nops = ec_vox_plan(g_vox_budget);
    std::vector<ShaderGl::VoxOp> ops(static_cast<size_t>(nops));
    for (int i = 0; i < nops; ++i) ops[size_t(i)] = {ec_vox_op(i, 0), ec_vox_op(i, 1), ec_vox_op(i, 2), ec_vox_op(i, 3)};
    ShaderGl::VoxFrame vf;
    vf.ops = ops.data(); vf.n_ops = nops; vf.cells = ec_vox_cells(); vf.heights = ec_vox_heights(); vf.display = ec_vox_info(7);
    vf.look = ec_vox_look(); vf.look_ver = ec_vox_info(6); vf.look_h = ec_vox_info(12);
    for (int d = 0; d < 3; ++d) vf.dims[d] = ec_vox_info(1 + d);
    vf.dims[3] = ec_vox_info(4);
    far_fill(sg, vf);
    sg.vox_frame(vf);
    sun_sync(sg);
  }
  for (int i = 0; i < n; ++i) {
    ShaderGl::CallDesc& c = calls[size_t(i)];
    const int k = ec_shade_info(i, 0);
    if (size_t(k) >= prog_of.size()) prog_of.resize(size_t(k) + 1, -2);
    if (prog_of[size_t(k)] == -2) {
      std::vector<std::string> names;
      std::vector<int> kinds;
      const int nu = ec_shader_info(k, 0);
      for (int u = 0; u < nu; ++u) { names.push_back(ec_shader_uniform_name(k, u)); kinds.push_back(ec_shader_uniform_kind(k, u) == 0 ? 0 : 1); }
      std::vector<std::string> anames;
        for (int a = 0; a < ec_shader_array_count(k); ++a) anames.push_back(ec_shader_array_name(k, a));
        uint64_t h = uint64_t(uint32_t(ec_shader_info(k, 2))) | (uint64_t(uint32_t(ec_shader_info(k, 3))) << 32);
      const double t0 = now_ms();
      std::string text(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k)));
      if (!g_glsl_edit.first.empty()) { const size_t at = text.find(g_glsl_edit.first); if (at != std::string::npos) { text.replace(at, g_glsl_edit.first.size(), g_glsl_edit.second); h ^= 0xC0FFEEull; } else std::fprintf(stderr, "glsl edit: text not found\n"); }
      prog_of[size_t(k)] = sg.add_program(h, text, names, kinds, err, anames);
      if (compile_ms) *compile_ms += now_ms() - t0;
      if (prog_of[size_t(k)] < 0) return false;
    }
    c.prog = prog_of[size_t(k)];
    c.x0 = ec_shade_info(i, 1); c.y0 = ec_shade_info(i, 2); c.x1 = ec_shade_info(i, 3); c.y1 = ec_shade_info(i, 4);
    c.cam_x = ec_shade_info(i, 5); c.cam_y = ec_shade_info(i, 6); c.frame = ec_shade_info(i, 7);
    c.dl = ec_shade_info(i, 8); c.plane = ec_shade_info(i, 9) != 0;
    c.pal0 = ec_shade_info(i, 11); c.pal1 = ec_shade_info(i, 12);
    c.uniforms = ec_shade_uniforms(i); c.n_uniforms = ec_shade_info(i, 13);
    c.snap_fb = ec_shade_snap_fb(i); c.snap_lp = ec_shade_snap_lp(i);
    c.serial = ec_shade_info(i, 16); c.reads_last = (ec_shader_info(k, 1) & 64) != 0;
    c.vcam = ec_shade_vcam(i); c.sun = ec_shade_sun(i); c.sun_buf = ec_shade_info(i, 17); if (c.sun) { const float* now = c.sun; static float held[9]; std::memcpy(held, g_sun_last, sizeof held); if (g_sun_last_ok && g_sun_old) c.sun = held; std::memcpy(g_sun_last, now, sizeof g_sun_last); g_sun_last_ok = true; if (g_sun_nohome) { static float nh[9]; std::memcpy(nh, c.sun, sizeof nh); nh[7] = nh[8] = 0.0f; c.sun = nh; } } c.vend = ec_shade_vend(i); if (i == 0) g_last_vend4 = c.vend ? c.vend[4] : -1; c.aim = ec_shade_aim(i); const int sr = ec_shader_see_info(ec_shade_info(i, 0)); if (sr) { const int sk = ec_shader_info(k, 9); c.see_endless = sk >= 1; c.see_far = sk == 2; c.see = sk == 2 ? ec_see_glsl_far() : (c.see_endless ? ec_see_glsl_endless() : ec_see_glsl()); { const int bx = ec_vox_boxes(); const char* cl = bx && !g_no_boxes && !g_no_clear && ec_vox_clear() ? ec_see_glsl_clear(sk) : nullptr; if (cl && !*cl) cl = nullptr; c.see_boxes = cl ? cl : (bx && !g_no_boxes ? ec_see_glsl_boxes(sk) : nullptr); c.see_clear = cl != nullptr; c.see_alone = bx == 2; } c.see_reach = 176.0f; if (sr > 1) std::memcpy(&c.see_reach, ec_shade_uniforms(i) + (sr - 2), 4); }
    if (c.see && !g_glsl_edit.first.empty()) { static std::string edited; edited = c.see; const size_t at = edited.find(g_glsl_edit.first); if (at != std::string::npos) { edited.replace(at, g_glsl_edit.first.size(), g_glsl_edit.second); c.see = edited.c_str(); } }   // (the control edits the walk pass's text, too)
    c.fuse_ok = g_fuse_mode == 2 && (ec_shader_info(k, 1) & 3) == 0;
    c.n_arrays = std::min(ec_shader_array_count(k), int(ShaderGl::CallDesc::kMaxArrays));
    for (int a = 0; a < c.n_arrays; ++a) { c.arr_id[a] = ec_shader_array_id(k, a); c.arr_data[a] = ec_shader_array_data(k, a); c.arr_len[a] = ec_shader_array_len(k, a); }
  }
  sg.set_away(ec_away_hu(), ec_away_dist());
  const double t0 = now_ms();
  if (g_ahead && n == 1) g_ahead_n += sg.see_ahead(calls[0]);
  if (!sg.render(ec_framebuffer(), ec_light_plane(), disp[2] != 0, calls.data(), n, err)) return false;
  if (g_fuse_mode) { r.gpu_ms = now_ms() - t0; return true; }   // the window is drawn from here, not the read-back
  r.gpu_idx.assign(23040, 0);
  r.gpu_lvl.assign(23040, 0);
  if (!sg.read_back(r.gpu_idx.data(), r.gpu_lvl.data())) { err = "read_back failed"; return false; }
  r.gpu_ms = now_ms() - t0;
  return true;
}


// ------------------------------------------------------------------------------------------------------------------------------
// The block world in a shader (plan_GPU_SHADERS stage 5): console/tests/shaders_vox
std::string repl(std::string t, const std::string& from, const std::string& to, bool* found = nullptr) {
  const size_t at = t.find(from);
  if (found) *found = at != std::string::npos;
  if (at != std::string::npos) t.replace(at, from.size(), to);
  return t;
}
std::string repl_all(std::string t, const std::string& from, const std::string& to) {
  size_t at = 0;
  while ((at = t.find(from, at)) != std::string::npos) { t.replace(at, from.size(), to); at += to.size(); }
  return t;
}
bool load_src(const std::string& text, int ticks_after = 0) {
  char* buf = ec_src_buffer(int(text.size()));
  std::memcpy(buf, text.data(), text.size());
  const bool good = ec_load(int(text.size()), 1) >= 0;
  if (!good) std::fprintf(stderr, "%s\n", ec_diag_ptr());
  for (int t = 0; good && t < ticks_after; ++t) ec_tick(0);
  return good;
}
// One frame, drawn the way `how` says: 0 the core's own picture (CPU), 1 ShaderGl. Returns the 160 x 144 colours.
std::vector<uint8_t> picture(ShaderGl& sg, int how, const std::string& src, int ticks, std::string& err) {
  std::vector<uint8_t> out;
  sg.clear_programs();
  ec_shade_host(how);
  if (!load_src(src, ticks)) { err = "load"; return out; }
  if (how == 0) {
    out.assign(ec_framebuffer(), ec_framebuffer() + 23040);
  } else {
    std::vector<int> prog_of;
    Compared r;
    if (!draw_gpu(sg, prog_of, r, err, nullptr)) return out;
    out = r.gpu_idx;
  }
  ec_shade_host(0);
  return out;
}
struct Diff { int total = 0, interior = 0; };
// Pixels where a and b differ; "interior" ones have no other colour within 2 pixels in `a` (an edge may move a pixel, the middle of a face may not).
Diff compare_pics(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  Diff d;
  if (a.size() != 23040 || b.size() != 23040) { d.total = d.interior = 23040; return d; }
  for (int y = 0; y < 144; ++y)
    for (int x = 0; x < 160; ++x) {
      if (a[size_t(y * 160 + x)] == b[size_t(y * 160 + x)]) continue;
      ++d.total;
      bool edge = false;
      for (int dy = -2; dy <= 2 && !edge; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
          const int xx = x + dx, yy = y + dy;
          if (xx < 0 || yy < 0 || xx >= 160 || yy >= 144) continue;
          if (a[size_t(yy * 160 + xx)] != a[size_t(y * 160 + x)] || b[size_t(yy * 160 + xx)] != b[size_t(y * 160 + x)]) { edge = true; break; }
        }
      if (!edge) ++d.interior;
    }
  return d;
}
int count_of(const std::vector<uint8_t>& a, int colour) {
  int n = 0;
  for (uint8_t v : a) n += v == colour;
  return n;
}
void write_ppm(const std::string& dir, const std::string& name, const std::vector<uint8_t>& px) {
  if (dir.empty() || px.size() != 23040) return;
  std::FILE* f = std::fopen((dir + "/" + name + ".ppm").c_str(), "wb");
  if (!f) return;
  const uint8_t* pal = ec_palette_rgba();
  std::fprintf(f, "P6\n160 144\n255\n");
  for (uint8_t v : px) { std::fputc(pal[(v & 15) * 4], f); std::fputc(pal[(v & 15) * 4 + 1], f); std::fputc(pal[(v & 15) * 4 + 2], f); }
  std::fclose(f);
}

// the same with the light applied (a level 0..100 dims the colour; 255 is full): the display's own dither and bloom are not applied
void write_ppm_lit(const std::string& dir, const std::string& name, const std::vector<uint8_t>& px, const std::vector<uint8_t>& lvl) {
  if (dir.empty() || px.size() != 23040 || lvl.size() != 23040) return;
  std::FILE* f = std::fopen((dir + "/" + name + ".ppm").c_str(), "wb");
  if (!f) return;
  const uint8_t* pal = ec_palette_rgba();
  std::fprintf(f, "P6\n160 144\n255\n");
  for (size_t i = 0; i < px.size(); ++i) {
    const double k = lvl[i] > 100 ? 1.0 : 0.2 + 0.8 * lvl[i] / 100.0;
    for (int c = 0; c < 3; ++c) std::fputc(int(pal[(px[i] & 15) * 4 + size_t(c)] * k + 0.5), f);
  }
  std::fclose(f);
}

// Runs the world frames the way a host does (plan, carry out, draw) and checks the copy the next frame would draw from, byte for byte.
struct CopyCheck {
  int frames = 0, ready_frames = 0, mismatches = 0, first_bad_tick = -1;
  long long calls_at[128] = {}, bytes_at[128] = {};
};
bool exec_plan(ShaderGl& sg, int budget) {
  if (!ec_vox_info(0)) return true;
  ec_vox_rects(g_vox_rects);
  const int nops = ec_vox_plan(budget);
  std::vector<ShaderGl::VoxOp> ops(static_cast<size_t>(nops));
  for (int i = 0; i < nops; ++i) ops[size_t(i)] = {ec_vox_op(i, 0), ec_vox_op(i, 1), ec_vox_op(i, 2), ec_vox_op(i, 3)};
  ShaderGl::VoxFrame vf;
  vf.ops = ops.data(); vf.n_ops = nops; vf.cells = ec_vox_cells(); vf.heights = ec_vox_heights(); vf.display = ec_vox_info(7);
  vf.look = ec_vox_look(); vf.look_ver = ec_vox_info(6); vf.look_h = ec_vox_info(12);
  for (int d = 0; d < 3; ++d) vf.dims[d] = ec_vox_info(1 + d);
  vf.dims[3] = ec_vox_info(4);
  sg.vox_frame(vf);
  return true;
}
bool copy_equals_world(ShaderGl& sg, int copy) {
  std::vector<uint8_t> gpu;
  if (!sg.read_vox_copy(copy, gpu)) return false;
  const size_t n = size_t(ec_vox_info(5)) * 2048;
  if (!(gpu.size() == n && ec_vox_cells() && std::memcmp(gpu.data(), ec_vox_cells(), n) == 0)) return false;
  // a copy is ready only when its map of heights (u_vh) is the core's too
  std::vector<uint8_t> map;
  if (!sg.read_vox_map(copy, map) || !ec_vox_heights()) return false;
  return map.size() == 256u * 576u * 4u && std::memcmp(map.data(), ec_vox_heights(), map.size()) == 0;
}

void vox_tests(ShaderGl& sg, const std::string& repo, const std::string& outdir) {
  std::string err;
  auto rd = [&](const char* name) { std::string t; if (!read_file(repo + "/console/tests/shaders_vox/" + name, t)) { ok(false, std::string("read ") + name); } return t; };
  // ---- 1. the view: vox_draw against the shader, the same world and camera, flat light and flat colours ----
  {
    const std::string src = rd("view.ember");
    const std::string cpu_src = repl(src, "global g_cpu: i64 = 0;", "global g_cpu: i64 = 1;");
    const std::vector<uint8_t> A = picture(sg, 0, cpu_src, 3, err), B = picture(sg, 0, src, 3, err), C = picture(sg, 1, src, 3, err);
    ok(A.size() == 23040 && B.size() == 23040 && C.size() == 23040, "vox view: the three pictures were made (" + err + ")");
    write_ppm(outdir, "vox_view.voxdraw", A); write_ppm(outdir, "vox_view.cpu_shader", B); write_ppm(outdir, "vox_view.gpu_shader", C);
    // the CPU's sky is a dither of its two sky colours; the shader returns one of them: the two sky colours count as one here
    auto sky1 = [](std::vector<uint8_t> v) { for (uint8_t& c : v) if (c == 2) c = 1; return v; };
    const Diff ab = compare_pics(sky1(A), sky1(B)), ac = compare_pics(sky1(A), sky1(C)), bc = compare_pics(B, C);
    std::printf("VOX_VIEW vox_draw vs cpu shader: %d px differ (%d inside a face); vs gpu shader: %d (%d inside); cpu vs gpu shader: %d (%d inside)\n",
                ab.total, ab.interior, ac.total, ac.interior, bc.total, bc.interior);
    int kinds = 0;
    for (int c = 9; c <= 15; ++c) kinds += count_of(A, c) > 50;
    ok(kinds >= 5, "vox view: the picture shows at least 5 block faces of different kinds (ground, pillar sides and top, wall, grate...): " + std::to_string(kinds));
    // tolerance (plan 5.4): at most 1.5% of the pixels differ, none inside a face (an edge pixel may go either way: the ray is walked in fixed point on one and float on the other)
    ok(ab.interior == 0 && ab.total * 1000 <= 23040 * 15, "vox view: the CPU shader matches vox_draw (<= 1.5% of pixels, none inside a face)");
    ok(ac.interior == 0 && ac.total * 1000 <= 23040 * 15, "vox view: the GPU shader matches vox_draw (<= 1.5% of pixels, none inside a face)");
    ok(bc.total * 1000 <= 23040 * 5, "vox view: the GPU shader matches the CPU shader (<= 0.5%)");
    // controls: a camera moved by one block, a changed texture colour, and a missing block each have to be seen
    {
      const std::string moved = repl(src, "vox_cam(16 * 256", "vox_cam(17 * 256");
      const std::vector<uint8_t> M = picture(sg, 1, moved, 3, err);
      const Diff d = compare_pics(sky1(A), sky1(M));
      std::printf("VOX_VIEW_CONTROL camera one block aside: %d px differ\n", d.total);
      ok(d.total > 23040 / 20, "vox view control: a camera moved by one block is seen by the comparison");
      const std::vector<uint8_t> T = picture(sg, 1, repl_all(src, "AAAAAAAA", "DDDDDDDD"), 3, err);
      const Diff t = compare_pics(sky1(A), sky1(T));
      ok(t.total > 23040 / 50, "vox view control: a changed texture colour is seen by the comparison (" + std::to_string(t.total) + " px)");
      const std::vector<uint8_t> P = picture(sg, 1, repl(src, "1, 0 - 1);\n    vox_box(14", "0, 0 - 1);\n    vox_box(14"), 3, err);   // the ground box gone
      ok(compare_pics(sky1(A), sky1(P)).total > 23040 / 20, "vox view control: a world without its ground is seen by the comparison");
    }
  }
  // ---- 1b. blocks that are not cubes (plan_BLOCK_SHAPES.md): stairs, slabs, panels, a leaf and a post from every side and from inside a leaf's cell; the graphics chip (its second pass), the
  //      processor's walk and vox_draw see the same boxes ----
  {
    const std::string src = rd("shapes_view.ember");
    const std::string cam0 = "vox_cam(16 * 256, 8 * 256, 1 * 256);\n    vox_look(0, 0 - 250, 40, 0);";
    struct View { const char* name; const char* cam; };
    // (cameras at odd numbers of 1/256 block: an eye exactly on the border of a cell or on half a block gives rays that meet an edge exactly, which the two walks may settle either way)
    const View views[] = {
      {"south", "vox_cam(16 * 256 + 97, 8 * 256 + 83, 1 * 256 + 61);\n    vox_look(0, 0 - 250, 40, 0);"},
      {"west", "vox_cam(2 * 256 + 41, 8 * 256 + 83, 16 * 256 + 77);\n    vox_look(1024, 0 - 250, 40, 0);"},
      {"north", "vox_cam(16 * 256 + 97, 8 * 256 + 83, 30 * 256 + 53);\n    vox_look(2048, 0 - 250, 40, 0);"},
      {"east", "vox_cam(30 * 256 + 59, 8 * 256 + 83, 16 * 256 + 101);\n    vox_look(3072, 0 - 250, 40, 0);"},
      {"above", "vox_cam(4 * 256 + 37, 14 * 256 + 83, 4 * 256 + 71);\n    vox_look(512, 0 - 450, 40, 0);"},
      {"in a leaf's cell", "vox_cam(19 * 256 + 117, 4 * 256 + 203, 17 * 256 + 139);\n    vox_look(3072, 0 - 40, 40, 0);"},
      {"in the doorway", "vox_cam(15 * 256 + 117, 4 * 256 + 203, 14 * 256 + 79);\n    vox_look(0, 0 - 40, 40, 0);"},
    };
    if (src.find(cam0) == std::string::npos) ok(false, "shapes view: the fixture's camera line is there");
    auto sky1 = [](std::vector<uint8_t> v) { for (uint8_t& c : v) if (c == 2) c = 1; return v; };
    std::vector<uint8_t> first_voxdraw, doorway_chip;   // (the chip's picture of the first view) std::string first_cam;
    for (const View& v : views) {
      const std::string s1 = repl(src, cam0, v.cam);
      const std::string cpu_src = repl(s1, "global g_cpu: i64 = 0;", "global g_cpu: i64 = 1;");
      const std::vector<uint8_t> A = picture(sg, 0, cpu_src, 3, err), B = picture(sg, 0, s1, 3, err), C = picture(sg, 1, s1, 3, err);
      ok(A.size() == 23040 && B.size() == 23040 && C.size() == 23040, std::string("shapes view ") + v.name + ": the three pictures were made (" + err + ")");
      write_ppm(outdir, std::string("vox_shapes.") + v.name + ".voxdraw", A); write_ppm(outdir, std::string("vox_shapes.") + v.name + ".cpu_shader", B); write_ppm(outdir, std::string("vox_shapes.") + v.name + ".gpu_shader", C);
      const Diff ab = compare_pics(sky1(A), sky1(B)), ac = compare_pics(sky1(A), sky1(C)), bc = compare_pics(B, C);
      std::printf("VOX_SHAPES %s: vox_draw vs cpu shader %d px (%d inside a face); vs gpu shader %d (%d inside); cpu vs gpu shader %d (%d inside)\n", v.name, ab.total, ab.interior, ac.total, ac.interior, bc.total, bc.interior);
      int kinds = 0; for (int c = 10; c <= 15; ++c) kinds += count_of(A, c) > 20;
      ok(kinds >= (std::string(v.name) == "in the doorway" ? 1 : 2), std::string("shapes view ") + v.name + ": the picture shows the shapes (" + std::to_string(kinds) + " kinds of colour)");
      // the chip's second pass draws what the processor's walk draws; vox_draw draws rows of two pixels (the same boxes, 5% of the pixels at the edges of thin shapes may differ)
      ok(bc.total * 1000 <= 23040 * 5, std::string("shapes view ") + v.name + ": the chip matches the processor (<= 0.5%) " + std::to_string(bc.total));
      ok(ab.total * 1000 <= 23040 * 50 && ac.total * 1000 <= 23040 * 50, std::string("shapes view ") + v.name + ": the processor and the chip match vox_draw's rows of two pixels (<= 5%) " + std::to_string(ab.total) + " " + std::to_string(ac.total));
      if (first_voxdraw.empty()) first_voxdraw = C;
      if (std::string(v.name) == "in the doorway") doorway_chip = C;
    }
    // ... and from many places chosen by a fixed seed (SHAPES_PLACES of them, 200 when it is not set), a third of them with the eye inside the cell of a shape (the chip then walks alone, in one
    // flat loop, where the processor walks its nested loops): the chip against the processor. Half of them in a world whose leaves, panels and stairs are cut out (a ladder, a shutter: a
    // clear texel of a box lets the ray through to the next box or the next cell).
    {
      const char* pe = std::getenv("SHAPES_PLACES");
      const int places = pe ? std::atoi(pe) : 200;
      const std::string holes = repl(repl(repl(repl_all(repl_all(src, "DDDDDDDD", "D.DD.D.D"), "CCCCCCCC", ".CC..CC."), "vox_block(12, 4, 4, 2 + 16 * 256);", "vox_block(12, 4, 4, 2 + 4 + 16 * 256);"),
                                          "vox_block(9, 3, 3, 2 + 13 * 256);", "vox_block(9, 3, 3, 2 + 4 + 13 * 256);"), "vox_block(11, 3, 3, 2 + 15 * 256);", "vox_block(11, 3, 3, 2 + 4 + 15 * 256);");
      ok(holes.find("2 + 4 + 16 * 256") != std::string::npos && holes.find("D.DD.D.D") != std::string::npos, "shapes places: the cut-out world was made");
      {   // (the cut-out world is another picture: a shutter seen from three blocks away shows what is behind its clear texels)
        const std::string cam = "vox_cam(21 * 256 + 153, 5 * 256 + 101, 19 * 256 + 103);\n    vox_look(3072, 0, 40, 0);";
        const Diff d = compare_pics(picture(sg, 1, repl(src, cam0, cam), 3, err), picture(sg, 1, repl(holes, cam0, cam), 3, err));
        ok(d.total * 100 > 23040, "shapes places: the clear texels of a cut-out panel show what is behind it (" + std::to_string(d.total) + " px differ from the solid panel)");
      }
      // the fixture's colour says which block is at a pixel. This one says the rest of the hit as well: its cell, its face, how far it is (in half blocks), where on the face (in quarters) and
      // whether the face lies inside its cell: a hit on the wrong box of a stair, on the wrong face or at the wrong depth is another colour
      const std::string paint = "    return lit(vox_paint(h), 100);";
      const std::string told = "    let inner: i64 = (h.out.x * h.out.x + h.out.y * h.out.y + h.out.z * h.out.z) < 0.999 ? 1 : 0;\n"
                               "    return lit(2 + (h.side * 3 + (floor(h.far * 2.0) as i64) + (floor(h.u * 4.0) as i64) * 5 + (floor(h.v * 4.0) as i64) * 7 + h.x + h.y * 2 + h.z * 3 + inner * 6 + h.id) % 14, 100);";
      ok(src.find(paint) != std::string::npos, "shapes places: the fixture's colour line is there");
      static const int in_shape[][3] = {{19, 4, 17}, {19, 5, 17}, {15, 4, 14}, {16, 5, 14}, {14, 4, 10}, {17, 4, 11}, {14, 5, 7}, {15, 7, 9}, {21, 4, 6}, {22, 5, 6}, {15, 4, 18}, {16, 4, 19}, {17, 4, 19}, {13, 4, 20}, {13, 4, 16}, {12, 5, 18}, {19, 5, 19}};
      uint32_t r = 0x51A9E5u;
      auto rnd = [&](int n) { r = r * 1664525u + 1013904223u; return int((r >> 8) % uint32_t(n)); };
      int worst = 0, bad = 0, eye_in = 0; std::string worst_cam;
      for (int i = 0; i < places; ++i) {
        int x, y, z;
        if (i % 3 == 0) { const int* c = in_shape[rnd(int(sizeof in_shape / sizeof in_shape[0]))]; x = c[0] * 256 + 3 + 2 * rnd(125); y = c[1] * 256 + 3 + 2 * rnd(125); z = c[2] * 256 + 3 + 2 * rnd(125); ++eye_in; }
        else { x = 256 + 1 + 2 * rnd(15 * 256 - 1); y = 4 * 256 + 3 + 2 * rnd(5 * 128); z = 256 + 1 + 2 * rnd(15 * 256 - 1); }
        const std::string cam = "vox_cam(" + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(z) + ");\n    vox_look(" + std::to_string(rnd(4096)) + ", " + std::to_string(rnd(700) - 450) + ", 40, 0);";
        std::string s1 = repl((i & 1) ? holes : src, cam0, cam);
        if (i & 2) s1 = repl(s1, paint, told);   // every other pair of places: the colour says the whole hit, not the block alone
        const std::vector<uint8_t> B = picture(sg, 0, s1, 3, err), C = picture(sg, 1, s1, 3, err);
        if (B.size() != 23040 || C.size() != 23040) { ok(false, "shapes places: the pictures of place " + std::to_string(i) + " were made (" + err + ")"); break; }
        const Diff bc = compare_pics(B, C);
        if (bc.total > worst) { worst = bc.total; worst_cam = cam; }
        if (bc.total * 1000 > 23040 * 5) { ++bad; if (bad <= 8) std::printf("VOX_SHAPES_PLACE %d (%s world%s): chip vs processor %d px (%d inside a face): %s\n", i, (i & 1) ? "cut-out" : "solid", (i & 2) ? ", the whole hit" : "", bc.total, bc.interior, cam.c_str()); }
      }
      std::printf("VOX_SHAPES_PLACES %d places (%d with the eye in a shape's cell): worst %d px, %d over 0.5%%\n", places, eye_in, worst, bad);
      ok(bad == 0, "shapes places: the chip matches the processor (<= 0.5%) from " + std::to_string(places) + " places, worst " + std::to_string(worst) + " px at " + worst_cam);
    }
    // controls: the sides of the panels swapped in the world the chip sees (a door on the other side of its cell) and the steps' directions swapped must show in the comparison
    {
      const std::string s1 = repl(src, cam0, views[0].cam);
      const std::string s6 = repl(src, cam0, views[6].cam);   // the eye in front of a closed door's panel
      std::string swapped = repl(s6, "vox_block(8, 3, 3, 2 + 12 * 256);", "vox_block(8, 3, 3, 2 + 14 * 256);");
      swapped = repl(swapped, "vox_block(10, 3, 3, 2 + 14 * 256);", "vox_block(10, 3, 3, 2 + 12 * 256);");
      const std::vector<uint8_t> S = picture(sg, 1, swapped, 3, err);
      const Diff d = compare_pics(doorway_chip, S);
      std::printf("VOX_SHAPES_CONTROL two sides of the panels swapped: %d px differ\n", d.total);
      ok(d.total * 1000 > 23040 * 2, "shapes view control: panels on swapped sides are seen by the comparison (" + std::to_string(d.total) + " px)");
      std::string st = repl(s1, "vox_block(4, 2, 2, 2 + 8 * 256);", "vox_block(4, 2, 2, 2 + 10 * 256);");
      const std::vector<uint8_t> T = picture(sg, 1, st, 3, err);
      const Diff d2 = compare_pics(first_voxdraw, T);
      ok(d2.total * 1000 > 23040 * 2, "shapes view control: stairs turned the other way are seen by the comparison (" + std::to_string(d2.total) + " px)");
      std::string cube = repl(s1, "vox_block(4, 2, 2, 2 + 8 * 256);", "vox_block(4, 2, 2, 2);");
      const std::vector<uint8_t> Q = picture(sg, 1, cube, 3, err);
      ok(compare_pics(first_voxdraw, Q).total * 1000 > 23040 * 2, "shapes view control: stairs drawn as cubes are seen by the comparison");
    }
  }
  // ---- 1c. running water (docs/planning/plan_FLOW.md 8): a spring on a terrace, two falls and a hollow that fills; the chip's second pass draws the lowered, leaning surface from the rows 320 up of
  //      the map of heights, the processor's walk from the same rows: the same pictures from seven named views and from many places (FLOW_PLACES, 40 when it is not set), a third of them with
  //      the eye inside a cell of running water. A world where nothing runs is the same picture whether or not the cart asked for running liquid ----
  {
    const std::string src = rd("flow_view.ember");
    const std::string cam0 = "vox_cam(16 * 256 + 97, 16 * 256 + 83, 29 * 256 + 61);\n    vox_look(2048, 0 - 520, 40, 0);";
    const std::string arm = "    vox_flow(3, 4, 7 | (12 << 4) | (512 << 12) | (1 << 24), 0);", spring = "    put(16, 8, 7, 3);";
    ok(src.find(cam0) != std::string::npos && src.find(arm) != std::string::npos && src.find(spring) != std::string::npos, "flow view: the fixture's camera, arm and spring lines are there");
    const int ticks = 500;
    struct View { const char* name; const char* cam; };
    const View views[] = {
      {"from the south", "vox_cam(16 * 256 + 97, 16 * 256 + 83, 29 * 256 + 61);\n    vox_look(2048, 0 - 520, 40, 0);"},
      {"from above", "vox_cam(16 * 256 + 97, 21 * 256 + 83, 14 * 256 + 61);\n    vox_look(2048, 0 - 950, 40, 0);"},
      {"beside the brook", "vox_cam(19 * 256 + 41, 10 * 256 + 83, 7 * 256 + 77);\n    vox_look(3438, 0 - 330, 40, 0);"},
      {"at the first fall", "vox_cam(16 * 256 + 59, 9 * 256 + 101, 14 * 256 + 91);\n    vox_look(2048, 0 - 250, 40, 0);"},
      {"the hollow from the west", "vox_cam(3 * 256 + 37, 6 * 256 + 83, 22 * 256 + 55);\n    vox_look(1024, 0 - 350, 40, 0);"},
      {"eye in the brook", "vox_cam(16 * 256 + 117, 8 * 256 + 27, 8 * 256 + 139);\n    vox_look(0, 0 - 20, 40, 0);"},
      {"eye in the hollow", "vox_cam(15 * 256 + 101, 3 * 256 + 77, 22 * 256 + 111);\n    vox_look(512, 0 - 60, 40, 0);"},
    };
    auto sky1 = [](std::vector<uint8_t> v) { for (uint8_t& c : v) if (c == 2) c = 1; return v; };
    (void)sky1;
    std::vector<uint8_t> chip_first;
    for (const View& v : views) {
      const std::string s1 = repl(src, cam0, v.cam);
      const std::vector<uint8_t> B = picture(sg, 0, s1, ticks, err), C = picture(sg, 1, s1, ticks, err);
      ok(B.size() == 23040 && C.size() == 23040, std::string("flow view ") + v.name + ": the two pictures were made (" + err + ")");
      write_ppm(outdir, std::string("vox_flow.") + v.name + ".cpu_shader", B); write_ppm(outdir, std::string("vox_flow.") + v.name + ".gpu_shader", C);
      const Diff bc = compare_pics(B, C);
      const int wet = count_of(C, 12);
      const Diff vs_dry = compare_pics(C, picture(sg, 1, repl(repl(src, arm, ""), cam0, v.cam), ticks, err));   // (the same view of a world that never ran)
      std::printf("VOX_FLOW %s: cpu vs gpu shader %d px (%d inside a face), %d px of water, %d px differ from the world that never ran\n", v.name, bc.total, bc.interior, wet, vs_dry.total);
      ok(bc.total * 1000 <= 23040 * 5, std::string("flow view ") + v.name + ": the chip matches the processor (<= 0.5%) " + std::to_string(bc.total));
      ok(std::string(v.name).find("eye") != std::string::npos || vs_dry.total * 1000 > 23040 * 2, std::string("flow view ") + v.name + ": the picture shows the running water (" + std::to_string(vs_dry.total) + " px differ from the world that never ran)");
      if (chip_first.empty()) chip_first = C;
    }
    {   // the same brook through a wall of clear glass right before the eye, bent, and through a second one behind it: the pass with clear blocks draws running water as the pass of the shapes does
      const std::string sky = "    vox_sky(1, 2, 0, 0);";
      const std::string s1 = repl(src, sky, "    vox_block(5, 1, 1, 33 * 256);\n    vox_box(0 | (4 << 8) | (28 << 16), 31 | (20 << 8) | (28 << 16), 5, 0 - 1);\n    vox_box(0 | (4 << 8) | (26 << 16), 31 | (20 << 8) | (26 << 16), 5, 0 - 1);\n" + sky);
      const std::vector<uint8_t> B = picture(sg, 0, s1, ticks, err), C = picture(sg, 1, s1, ticks, err);
      const int clear = ec_vox_clear(), open = count_of(chip_first, 12), wet = count_of(C, 12);
      const Diff bc = compare_pics(B, C);
      std::printf("VOX_FLOW through two panes: cpu vs gpu shader %d px, %d px of water (%d without the glass)\n", bc.total, wet, open);
      ok(clear == 1 && B.size() == 23040 && C.size() == 23040 && bc.total * 1000 <= 23040 * 5, "flow view through glass: the chip matches the processor (" + std::to_string(bc.total) + " px, " + err + ")");
      ok(open > 300 && wet * 10 > open * 7 && wet * 10 < open * 13, "flow view through glass: the running water is seen behind the panes (" + std::to_string(wet) + " px, without them " + std::to_string(open) + ")");
    }
    {
      const char* pe = std::getenv("FLOW_PLACES");
      const int places = pe ? std::atoi(pe) : 40;
      static const int in_water[][3] = {{16, 8, 8}, {16, 8, 9}, {15, 8, 7}, {16, 6, 11}, {16, 6, 13}, {15, 3, 22}, {16, 3, 23}, {13, 3, 21}, {16, 4, 17}, {16, 4, 19}, {14, 4, 20}};
      uint32_t r = 0xF10A7u;
      auto rnd = [&](int n) { r = r * 1664525u + 1013904223u; return int((r >> 8) % uint32_t(n)); };
      int worst = 0, bad = 0, eye_in = 0; std::string worst_cam;
      for (int i = 0; i < places; ++i) {
        int x, y, z;
        if (i % 3 == 0) { const int* c = in_water[rnd(int(sizeof in_water / sizeof in_water[0]))]; x = c[0] * 256 + 3 + 2 * rnd(125); y = c[1] * 256 + 3 + 2 * rnd(60); z = c[2] * 256 + 3 + 2 * rnd(125); ++eye_in; }
        else { x = 256 + 1 + 2 * rnd(30 * 128 - 1); y = 4 * 256 + 3 + 2 * rnd(14 * 128); z = 256 + 1 + 2 * rnd(30 * 128 - 1); }
        const std::string cam = "vox_cam(" + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(z) + ");\n    vox_look(" + std::to_string(rnd(4096)) + ", " + std::to_string(rnd(900) - 700) + ", 40, 0);";
        const std::string s1 = repl(src, cam0, cam);
        const std::vector<uint8_t> B = picture(sg, 0, s1, ticks, err), C = picture(sg, 1, s1, ticks, err);
        if (B.size() != 23040 || C.size() != 23040) { ok(false, "flow places: the pictures of place " + std::to_string(i) + " were made (" + err + ")"); break; }
        const Diff bc = compare_pics(B, C);
        if (bc.total > worst) { worst = bc.total; worst_cam = cam; }
        if (bc.total * 1000 > 23040 * 5) { ++bad; if (bad <= 8) std::printf("VOX_FLOW_PLACE %d: chip vs processor %d px (%d inside a face): %s\n", i, bc.total, bc.interior, cam.c_str()); }
      }
      std::printf("VOX_FLOW_PLACES %d places (%d with the eye in running water): worst %d px, %d over 0.5%%\n", places, eye_in, worst, bad);
      ok(bad == 0, "flow places: the chip matches the processor (<= 0.5%) from " + std::to_string(places) + " places, worst " + std::to_string(worst) + " px at " + worst_cam);
    }
    // the surface is lowered in both pictures, also in the first one of a world (its map of heights is made for it): the same wet cells as whole blocks, a liquid of the same colour that stands still,
    // draw more water. (Two pictures that both showed whole blocks were equal, too)
    {
      const std::string whole = repl(src, "    // flow_view_cam", "    g_t += 1;\n    if (g_t == " + std::to_string(ticks) + ") { vox_block(5, 3, 3, 1); for (let mut x: i64 = 0; x < 32; x += 1) { for (let mut z: i64 = 0; z < 32; z += 1) { for (let mut y: i64 = 1; y < 12; y += 1) { if (vox_get(x, y, z) == 4) { vox_set(x, y, z, 5); } } } } }\n    // flow_view_cam") + "\nglobal g_t: i64 = 0;\n";
      const std::vector<uint8_t> Q = picture(sg, 1, whole, ticks, err), P = picture(sg, 0, src, ticks, err), C = picture(sg, 1, src, ticks, err);
      const int q = count_of(Q, 12), p = count_of(P, 12), c = count_of(C, 12);
      std::printf("VOX_FLOW_LOWERED water as whole blocks %d px, running %d px on the processor, %d px on the chip\n", q, p, c);
      ok(Q.size() == 23040 && q - p > 300 && q - c > 300, "flow view: the running water stands lower than whole blocks on both (" + std::to_string(q) + ", " + std::to_string(p) + ", " + std::to_string(c) + " px, " + err + ")");
    }
    // the same water with pictures on its blocks, read by vox_skin (its smaller pictures and patches; the running block once as a cube, once as loose stuff whose top slides and glows) and by vox_run:
    // height and way are in the colour, so a wrong one is seen, near by and from twenty blocks
    {
      std::string art = src;
      for (const char* c : {"9", "A", "B", "C"}) {
        const std::string l = std::string(8, *c), row = "        " + l + "\n", four = row + row + row + row;
        std::string x = l, y = l; x[2] = '7'; y[5] = 'D'; y[6] = 'D';
        art = repl(art, four, "        " + x + "\n" + row + "        " + y + "\n" + row);
      }
      art = repl(art, "return lit(vox_paint(h), 100);", "let k: i64 = vox_skin(h, 1.3); let r: i64 = vox_run(h); return lit((k & 15) ^ (r & 7) ^ ((r >> 4) & 3), clamp((vox_skin_light(k) * 60.0) as i64, 0, 100));");
      const std::string loose = repl(art, "vox_block(4, 3, 3, 1);", "vox_block(4, 3, 3, 1 + 40 * 256);");
      static const char* const cams[] = {"vox_cam(16 * 256 + 97, 16 * 256 + 83, 29 * 256 + 61);\n    vox_look(2048, 0 - 520, 40, 0);", "vox_cam(19 * 256 + 41, 10 * 256 + 83, 7 * 256 + 77);\n    vox_look(3438, 0 - 330, 40, 0);",
                                         "vox_cam(13 * 256 + 41, 5 * 256 + 83, 21 * 256 + 77);\n    vox_look(900, 0 - 400, 40, 0);", "vox_cam(31 * 256 + 41, 20 * 256 + 83, 31 * 256 + 77);\n    vox_look(2560, 0 - 500, 40, 0);"};
      int k = 0;
      for (const std::string& c : {art, loose}) for (const char* cam : cams) {
        const std::string s1 = repl(c, cam0, cam);
        const std::vector<uint8_t> B = picture(sg, 0, s1, ticks, err), C = picture(sg, 1, s1, ticks, err);
        const Diff bc = compare_pics(B, C);
        int colours[16] = {}, n = 0; for (const uint8_t v : C) ++colours[v & 15]; for (const int v : colours) n += v > 40;
        std::printf("VOX_FLOW_SKIN %d: cpu vs gpu shader %d px (%d inside a face), %d colours\n", k, bc.total, bc.interior, n);
        ok(C.size() == 23040 && bc.total * 1000 <= 23040 * 5 && n >= 6, "flow view with pictures on the water, place " + std::to_string(k) + ": the chip matches the processor (<= 0.5%) " + std::to_string(bc.total) + " px, " + std::to_string(n) + " colours, " + err);
        ++k;
      }
    }
    // a cart that never makes anything run, or that asks for running liquid in a world without a spring, draws every picture as before
    {
      const std::string off = repl(src, arm, "");
      const std::string dry = repl(src, spring, "");
      const std::string unarmed_dry = repl(off, spring, "");
      for (int how = 0; how < 2; ++how) {
        const std::vector<uint8_t> P = picture(sg, how, unarmed_dry, ticks, err), Q = picture(sg, how, dry, ticks, err);
        ok(P.size() == 23040 && Q.size() == 23040 && compare_pics(P, Q).total == 0, std::string("flow view: a cart that asks for running liquid but has no spring draws the same picture on the ") + (how ? "chip" : "processor") + " as one that never asked");
      }
      // controls: with the spring the picture has the water in it; and the chip's rows of heights made wrong (a running cell with no state: the spring in a world that was never armed, so
      // the rows are empty but the cells are there) are seen: the water is drawn as a whole block of its colour then, not lowered
      const std::vector<uint8_t> W = picture(sg, 1, src, ticks, err), N = picture(sg, 1, off, ticks, err);
      const Diff d = compare_pics(W, N);
      std::printf("VOX_FLOW_CONTROL with the water against a world that never ran: %d px differ\n", d.total);
      ok(d.total * 1000 > 23040 * 20, "flow view control: running water is seen by the comparison (" + std::to_string(d.total) + " px)");
    }
  }
  // ---- 2. sprites in front of and behind a hill ----
  {
    const std::string src = rd("sprites.ember");
    const std::string vox_src = repl(src, "global g_cpu: i64 = 0;", "global g_cpu: i64 = 1;");
    const std::string nodeep = repl(src, "return deep(vox_paint(h), 100, vox_depth(h));", "return lit(vox_paint(h), 100);");
    const std::string hud = repl(src, "global g_hud: i64 = 0;", "global g_hud: i64 = 1;");
    const auto G = picture(sg, 1, src, 3, err), C = picture(sg, 0, src, 3, err), V = picture(sg, 0, vox_src, 3, err), N = picture(sg, 1, nodeep, 3, err);
    const auto H1 = picture(sg, 1, hud, 3, err), H0 = picture(sg, 0, hud, 3, err);
    const std::string rev = repl(src, "global g_rev: i64 = 0;", "global g_rev: i64 = 1;");
    const std::string raydist = repl(src, "return deep(vox_paint(h), 100, vox_depth(h));", "return deep(vox_paint(h), 100, h.far);");   // control: the distance along the ray, not along the look axis
    const auto R1 = picture(sg, 1, rev, 3, err), R0 = picture(sg, 0, rev, 3, err);
    write_ppm(outdir, "vox_sprites.gpu", G); write_ppm(outdir, "vox_sprites.cpu", C); write_ppm(outdir, "vox_sprites.voxdraw", V); write_ppm(outdir, "vox_sprites.nodeep", N);
    ok(G.size() == 23040 && C.size() == 23040 && V.size() == 23040 && N.size() == 23040, "vox sprites: the pictures were made (" + err + ")");
    const int near_g = count_of(G, 15), near_c = count_of(C, 15), near_v = count_of(V, 15), far_g = count_of(G, 14), far_c = count_of(C, 14), far_v = count_of(V, 14), far_n = count_of(N, 14);
    std::printf("VOX_SPRITES near (colour F): gpu %d cpu %d vox_draw %d; far (colour E): gpu %d cpu %d vox_draw %d, without deep() %d\n", near_g, near_c, near_v, far_g, far_c, far_v, far_n);
    ok(near_g > 100 && near_c > 100 && near_v > 100, "vox sprites: the near sprite is drawn in front of the hill (all three ways)");
    // each sprite alone, GPU shader, CPU shader and vox_draw: what the land hides must be the same
    {
      auto alone = [&](int only, int how, const std::string& base) { return picture(sg, how, repl(base, "global g_only: i64 = 0;", "global g_only: i64 = " + std::to_string(only) + ";"), 3, err); };
      const int colours[4] = {0, 15, 14, 13};
      for (int only = 1; only <= 3; ++only) {
        const auto ag = alone(only, 1, src), ac = alone(only, 0, src), av = alone(only, 0, vox_src);
        const int cg = count_of(ag, colours[only]), cc = count_of(ac, colours[only]), cv = count_of(av, colours[only]);
        std::printf("VOX_SPRITE_ALONE %s (colour %d): gpu %d cpu shader %d vox_draw %d\n", only == 1 ? "near" : (only == 2 ? "far" : "behind the corner wall"), colours[only], cg, cc, cv);
        if (only == 1) ok(cg == cv && cc == cv && cv > 100, "vox sprites: the near sprite alone is whole, as vox_draw draws it (gpu " + std::to_string(cg) + ", cpu " + std::to_string(cc) + ", vox_draw " + std::to_string(cv) + ")");
        else ok(cv > 20 && std::abs(cg - cv) * 100 <= cv * 8 + 100 && std::abs(cc - cv) * 100 <= cv * 8 + 100, "vox sprites: the " + std::string(only == 2 ? "far" : "corner") + " sprite is hidden as vox_draw hides it (8%): gpu " + std::to_string(cg) + ", cpu " + std::to_string(cc) + ", vox_draw " + std::to_string(cv));
        if (only == 1) {   // with the others drawn too, in either order, the near one stays whole (a hidden far sprite must not wipe it out)
          ok(count_of(G, 15) == cv && count_of(C, 15) == cv, "vox sprites: with all three drawn, the near sprite is whole (" + std::to_string(count_of(G, 15)) + " of " + std::to_string(cv) + ")");
          ok(count_of(R1, 15) == cv && count_of(R0, 15) == cv, "vox sprites: far sprites drawn first, the near one is whole (" + std::to_string(count_of(R1, 15)) + ", cpu " + std::to_string(count_of(R0, 15)) + " of " + std::to_string(cv) + ")");
        }
        if (only == 3) {
          const auto dr = alone(3, 1, raydist);
          const int cr = count_of(dr, 13);
          ok(cr > cv + cv / 3, "vox sprites control: with the ray distance as depth the corner sprite shows through the wall (" + std::to_string(cr) + " against " + std::to_string(cv) + ")");
        }
      }
    }
    ok(far_g > 20 && far_c > 20 && far_v > 20, "vox sprites: the far sprite shows where the land is farther than it");
    ok(far_n > far_g + far_g / 4 && far_n > far_c + far_c / 4, "vox sprites control: without deep() the far sprite also shows over the hill (" + std::to_string(far_n) + " against " + std::to_string(far_g) + ")");
    ok(std::abs(far_g - far_c) * 25 <= far_c + 25, "vox sprites: GPU and CPU hide the far sprite alike");
    const Diff gc = compare_pics(G, C);
    ok(gc.total * 1000 <= 23040 * 5, "vox sprites: the GPU picture is the CPU picture (<= 0.5%): " + std::to_string(gc.total));
    int not4 = 0, not4c = 0;
    for (uint8_t v : H1) not4 += v != 4;
    for (uint8_t v : H0) not4c += v != 4;
    ok(H1.size() == 23040 && not4 == 0 && not4c == 0, "vox sprites: a rectangle drawn after the sprites covers them (no stale distance): gpu " + std::to_string(not4) + " cpu " + std::to_string(not4c) + " pixels not colour 4");
  }
  // ---- 2b. a stranger's shader: walks from nowhere, reads far outside the world, writes the world ----
  {
    const std::string src = rd("hostile.ember");
    const auto G = picture(sg, 1, src, 3, err), C = picture(sg, 0, src, 3, err);
    ok(G.size() == 23040 && C.size() == 23040, "vox hostile: drawn on the GPU and the CPU without a stop (" + err + ")");
    const Diff d = compare_pics(G, C);
    std::printf("VOX_HOSTILE gpu vs cpu: %d px differ; colours on the GPU: %d\n", d.total, int(std::set<int>(G.begin(), G.end()).size()));
    ok(d.total * 1000 <= 23040 * 5, "vox hostile: the GPU picture is the CPU picture (<= 0.5%)");
    ok(sg.version().size() > 0, "vox hostile: the context is still there");
    const std::string w = rd("writes.ember");
    ec_shade_host(0);
    char* buf = ec_src_buffer(int(w.size()));
    std::memcpy(buf, w.data(), w.size());
    const int rc = ec_load(int(w.size()), 1);
    ok(rc < 0 && std::string(ec_diag_ptr()).find("vox_set") != std::string::npos, "vox hostile: a shader that writes vox[x, y, z] is refused");
  }
  // ---- 2c. the voxel example, with its own Hit, View and walk, compiles and builds on the GPU as it was ----
  {
    std::string vsrc;
    ok(read_file(repo + "/console/examples/voxel.ember", vsrc), "vox example: read");
    sg.clear_programs();
    ec_shade_host(1);
    ok(load_src(vsrc, 3), "vox example: the voxel cart (its own Hit, View, ray and walk) loads");
    std::vector<int> prog_of;
    Compared r;
    std::string e2;
    ok(draw_gpu(sg, prog_of, r, e2, nullptr), "vox example: its shader builds and draws on the GPU (" + e2 + ")");
    ec_shade_host(0);
  }
  // ---- 3. every kind of change reaches the GPU: the copy drawn from equals the world, byte for byte ----
  {
    const std::string src0 = rd("changes.ember");
    sg.clear_programs();
    std::vector<int> prog_of;
    for (int pass = 0; pass < 5; ++pass) {   // 0 a small budget, 1 no limit, 2 no limit in the 128 x 48 x 128 world of the game, 3 the budget the hosts use (512 KB a frame), 4 no limit until tick 19, then 6000
      const int budget = pass == 0 ? 6000 : (pass == 3 ? 512 * 1024 : (1 << 30));   // small
      std::string src = src0;
      if (pass == 2) src = repl_all(repl_all(repl_all(src, "vox_new(64, 32, 64)", "vox_new(128, 48, 128)"), "63 | (3 << 8) | (63 << 16)", "127 | (3 << 8) | (127 << 16)"), "63 | (1 << 8) | (63 << 16)", "127 | (1 << 8) | (127 << 16)");
      g_vox_budget = budget;
      ec_shade_host(1);
      ok(load_src(src), "vox changes: the cart loads");
      ec_vox_gpu_reset();
      CopyCheck cc;
      int stale_snapshot_diffs = 0;
      std::vector<uint8_t> before;
      int wait_since[10] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, waited[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};   // per step: the frames from its tick until the drawn copy holds it
      long long c0 = sg.vox_calls(), b0 = sg.vox_bytes();
      struct Step { int t; const char* what; long long calls = 0, bytes = 0; };
      Step steps[] = {{1, "new world"}, {20, "one block"}, {30, "small box"}, {40, "ball"}, {52, "lamp at night"}, {62, "box"}, {64, "unpack"}, {70, "lamp out"}, {80, "new world same size"}, {90, "new world, other size"}};
      for (int t = 1; t <= 110; ++t) {
        if (pass == 4) { if (t == 19) g_vox_budget = 6000; }
        if (t == 20) before.assign(ec_vox_cells(), ec_vox_cells() + size_t(ec_vox_info(5)) * 2048);
        ec_tick(0);
        Compared r;
        if (!draw_gpu(sg, prog_of, r, err, nullptr)) { ok(false, "vox changes: draw at tick " + std::to_string(t) + ": " + err); break; }
        ++cc.frames;
        for (int k = 0; k < 10; ++k) if (t >= steps[k].t && waited[k] < 0 && ec_vox_info(8) == 1) waited[k] = t - steps[k].t;   // frames from the change until the drawn copy holds it (0: the same frame)
        if (ec_vox_info(8) == 1) {
          ++cc.ready_frames;
          if (!copy_equals_world(sg, ec_vox_info(7))) { ++cc.mismatches; if (cc.first_bad_tick < 0) cc.first_bad_tick = t; }
          if (t >= 20 && t < 28 && before.size() && pass >= 1) {   // control: against the world as it was before tick 20's block, the copy must differ
            std::vector<uint8_t> gpu;
            if (sg.read_vox_copy(ec_vox_info(7), gpu) && gpu.size() == before.size() && std::memcmp(gpu.data(), before.data(), before.size()) != 0) ++stale_snapshot_diffs;
          }
        }
        for (Step& s : steps)
          if (t >= s.t && t < s.t + 8) { s.calls += sg.vox_calls() - c0; s.bytes += sg.vox_bytes() - b0; }
        c0 = sg.vox_calls(); b0 = sg.vox_bytes();
      }
      {
        std::string w;
        for (int k = 0; k < 10; ++k) w += std::string(k ? ", " : "") + steps[k].what + " " + std::to_string(waited[k]);
        std::printf("VOX_LATENCY budget=%d frames from a change until the drawn copy holds it (at 60 frames a second one frame is 16.7 ms): %s\n", budget, w.c_str());
      }
      // let every copy catch up, then all three must equal the world
      for (int k = 0; k < 8; ++k) { g_vox_budget = 1 << 30; exec_plan(sg, 1 << 30); }
      int equal = 0;
      for (int c = 0; c < 3; ++c) equal += copy_equals_world(sg, c) ? 1 : 0;
      std::printf("VOX_CHANGES budget=%d frames=%d ready_frames=%d mismatches=%d copies_equal_world=%d/3 plans=%d calls_in_all=%d bytes_in_all=%d\n", budget, cc.frames, cc.ready_frames, cc.mismatches, equal,
                  ec_vox_stat(4), ec_vox_stat(2), ec_vox_stat(3));
      ok(cc.mismatches == 0, "vox changes (budget " + std::to_string(budget) + "): the copy drawn from equalled the world every frame it was reported ready (first bad tick " + std::to_string(cc.first_bad_tick) + ")");
      // the pin of the small budget (6000 bytes a frame) was 25 of 110 (34 measured) before the map of heights; the map adds 80 rows of 1,024 bytes to every fill of this 64 x 32 x 64 world
      // (131 KB of cells), and this run fills three new worlds: 14 measured, pinned at 10. Pass 3 is the hosts' real budget (512 KB: every change is drawn in the frame it
      // is made, VOX_LATENCY 0 everywhere, 110 of 110 ready); pass 4 has the world sent at once and the small budget only from tick 19 (61 measured, pinned at 50; old build 73)
      ok(cc.ready_frames >= (pass == 0 ? 10 : (pass == 4 ? 50 : 100)), "vox changes (budget " + std::to_string(budget) + "): the world was ready on most frames (" + std::to_string(cc.ready_frames) + " of " + std::to_string(cc.frames) + ")");
      ok(equal == 3, "vox changes (budget " + std::to_string(budget) + "): all three copies equal the world after the last change");
      ok(ec_vox_info(8) == 1, "vox changes (budget " + std::to_string(budget) + "): the world is ready at the end");
      if (pass >= 1) {
        ok(stale_snapshot_diffs > 0, "vox changes control: the readback can tell a copy that lacks a change (" + std::to_string(stale_snapshot_diffs) + " frames)");
        for (const Step& s : steps) std::printf("VOX_COST %s %-28s calls=%lld bytes=%lld (over 8 frames, all three copies)\n", pass == 2 ? "128x48x128" : "64x32x64", s.what, s.calls, s.bytes);
      }
    }
    g_vox_budget = 1 << 30;
    ec_shade_host(0);
  }
  // ---- 3b. the look table changes after the world was sent (vox_tex, vox_block): the GPU picture follows, and gpu() tells the truth ----
  {
    const std::string src = rd("looktable.ember");
    auto frames = [&](bool gpu_way, int upto, std::vector<std::vector<uint8_t>>& pics) {
      sg.clear_programs();
      ec_vox_gpu_reset();
      ec_shade_host(gpu_way ? 1 : 0);
      pics.assign(size_t(upto) + 1, {});
      if (!load_src(src)) return false;
      std::vector<int> prog_of;
      for (int t = 1; t <= upto; ++t) {
        ec_tick(0);
        if (gpu_way) {
          Compared r;
          if (!draw_gpu(sg, prog_of, r, err, nullptr)) return false;
          pics[size_t(t)] = r.gpu_idx;
        } else pics[size_t(t)].assign(ec_framebuffer(), ec_framebuffer() + 23040);
      }
      ec_shade_host(0);
      return true;
    };
    std::vector<std::vector<uint8_t>> G, C;
    ok(frames(true, 16, G) && frames(false, 16, C), "vox look table: drawn both ways (" + err + ")");
    if (G.size() == 17 && C.size() == 17) {
      const int at[3] = {6, 10, 16};   // before the change, after the new pixels of texture 0, after the block took texture 1
      const int want[3] = {9, 13, 10};
      int cnt[3];
      for (int k = 0; k < 3; ++k) {
        cnt[k] = count_of(G[size_t(at[k])], want[k]);
        const Diff d = compare_pics(G[size_t(at[k])], C[size_t(at[k])]);
        std::printf("VOX_LOOK tick %d: colour %d on the GPU %d px, cpu shader %d px, %d px differ\n", at[k], want[k], cnt[k], count_of(C[size_t(at[k])], want[k]), d.total);
        ok(cnt[k] > 2000 && d.total * 100 <= 23040, "vox look table: at tick " + std::to_string(at[k]) + " the GPU shows the block as it then was (colour " + std::to_string(want[k]) + ")");
      }
      ok(count_of(G[10], 9) < 100 && count_of(G[16], 13) < 100, "vox look table control: the old look is gone once the table changed (" + std::to_string(count_of(G[10], 9)) + ", " + std::to_string(count_of(G[16], 13)) + ")");
    }
    // gpu(): 0 with no GPU drawing, 2 while the world is still being sent, 1 once it is there, 0 again with the host off
    int g_off = -1, g_fill = -1, g_ready = -1, g_after = -1, g_mid = -1, frames_to_ready = 0, frames_to_copy = -1;
    {
      sg.clear_programs();
      ec_vox_gpu_reset();
      g_vox_budget = 6000;
      ec_shade_host(0);
      ok(load_src(src), "vox gpu(): the cart loads");
      ec_tick(0);
      g_off = int(ec_saves()[40]) - 100;
      ec_shade_host(1);
      std::vector<int> prog_of;
      for (int t = 0; t < 400; ++t) {
        ec_tick(0);
        if (t == 0) g_fill = int(ec_saves()[40]) - 100;
        Compared r;
        if (!draw_gpu(sg, prog_of, r, err, nullptr)) break;
        if (ec_vox_info(8) == 1 && ec_vox_info(11) == 0 && g_mid < 0) { ec_tick(0); g_mid = int(ec_saves()[40]) - 100; frames_to_copy = t; }   // the drawn copy is complete, the other two are not
        if (ec_vox_info(11) == 1) { ec_tick(0); g_ready = int(ec_saves()[40]) - 100; frames_to_ready = t; break; }
      }
      ec_shade_host(0);
      ec_tick(0);
      g_after = int(ec_saves()[40]) - 100;
      g_vox_budget = 1 << 30;
    }
    std::printf("VOX_GPU_STATE gpu() host off %d, while filling %d, drawn copy complete %d (after %d frames), settled %d (after %d frames), host off again %d\n", g_off, g_fill, g_mid, frames_to_copy, g_ready, frames_to_ready, g_after);
    ok(g_off == 0 && g_fill == 2 && g_mid == 2 && g_ready == 1 && g_after == 0 && frames_to_copy >= 0 && frames_to_ready > frames_to_copy, "vox gpu(): 0 with the host off, 2 while the world is sent (also once the drawn copy is complete: the other two copies are still owed), 1 when all three are there, 0 with the host off again");
    ok(frames_to_ready > 2, "vox gpu() control: the fill took more than a couple of frames at a budget of 6000 (" + std::to_string(frames_to_ready) + ")");
  }
  // ---- 3b. crosses: random rays through a world full of plants, the GPU against the CPU shader (the walk's block, side, distance, u, v, paint, light) ----
  // The block, the side and the paint must be equal on every ray. The distance, u and v are read back as numbers (five and three nibbles of 1/4096): the GPU may fuse a
  // multiply and an add, so they may differ by a few 1/4096. The light of a plant's picture (one cell, no blend) is equal too.
  {
    const std::string src = rd("plants.ember");
    const char* what[16] = {"block", "side", "far 0", "far 1", "far 2", "far 3", "far 4", "u 0", "u 1", "u 2", "v 0", "v 1", "v 2", "paint", "lamp light", "sky light"};
    std::vector<uint8_t> G[16], C[16];
    int nonblank = 0;
    for (int mode = 0; mode < 16; ++mode) {
      const std::string m = repl(src, "const MODE: i64 = 0;", "const MODE: i64 = " + std::to_string(mode) + ";");
      ec_vox_gpu_reset();
      G[mode] = picture(sg, 1, m, 46, err);
      C[mode] = picture(sg, 0, m, 46, err);
      ok(G[mode].size() == 23040 && C[mode].size() == 23040, std::string("plants: drawn both ways, ") + what[mode] + " (" + err + ")");
      if (G[mode].size() != 23040 || C[mode].size() != 23040) { G[mode].assign(23040, 0); C[mode].assign(23040, 0); continue; }
      std::set<int> seen(G[mode].begin(), G[mode].end());
      if (seen.size() > 2) ++nonblank;
    }
    write_ppm(outdir, "plants_block.gpu", G[0]);
    long exact_block = 0, exact_side = 0, exact_paint = 0, cross_hits = 0, cross_light_diff = 0, light_diff = 0;
    long far_exact = 0, far_big = 0, u_big = 0, v_big = 0, uv_exact = 0;
    int maxd_far = 0, maxd_u = 0, maxd_v = 0;
    for (size_t i = 0; i < 23040; ++i) {
      exact_block += G[0][i] == C[0][i]; exact_side += G[1][i] == C[1][i]; exact_paint += G[13][i] == C[13][i];
      auto num = [&](const std::vector<uint8_t> P[16], int base, int n) { int v = 0; for (int k = 0; k < n; ++k) v |= (P[base + k][i] & 15) << (4 * k); return v; };
      const int fg = num(G, 2, 5), fc = num(C, 2, 5), ug = num(G, 7, 3), uc = num(C, 7, 3), vg = num(G, 10, 3), vc = num(C, 10, 3);
      far_exact += fg == fc; uv_exact += ug == uc && vg == vc;
      if (G[0][i] != 0 && G[0][i] == C[0][i]) {   // a hit on both
        maxd_far = std::max(maxd_far, std::abs(fg - fc));
        if (G[1][i] == 4) { maxd_u = std::max(maxd_u, std::abs(ug - uc)); maxd_v = std::max(maxd_v, std::abs(vg - vc)); }
      }
      far_big += G[0][i] == C[0][i] && std::abs(fg - fc) > 2;
      u_big += G[0][i] == C[0][i] && G[1][i] == 4 && std::abs(ug - uc) > 2;
      v_big += G[0][i] == C[0][i] && G[1][i] == 4 && std::abs(vg - vc) > 2;
      const bool cross = G[0][i] == 12 || G[0][i] == 13;
      cross_hits += cross;
      for (int m = 14; m < 16; ++m) {
        if (cross) cross_light_diff += G[m][i] != C[m][i];
        else light_diff += std::abs(int(G[m][i]) - int(C[m][i])) > 1;
      }
    }
    std::printf("PLANTS 23040 random rays (%ld on a plant): block equal on %ld, side on %ld, paint on %ld; distance exactly equal on %ld (largest difference %d of 1/4096), u and v exactly equal on %ld (largest %d, %d of 1/4096); the light of a plant differs on %ld, elsewhere by more than one step on %ld\n",
                cross_hits, exact_block, exact_side, exact_paint, far_exact, maxd_far, uv_exact, maxd_u, maxd_v, cross_light_diff, light_diff);
    ok(exact_block == 23040 && exact_side == 23040 && exact_paint == 23040, "plants: the GPU walk finds the same block, side and paint as the CPU twin on 23,040 random rays");
    ok(far_big == 0 && u_big == 0 && v_big == 0, "plants: the distance, u and v agree within 2/4096 on every ray");
    ok(cross_light_diff == 0 && light_diff == 0, "plants: the light on a plant is equal on the GPU and the CPU");
    ok(cross_hits > 3000, "plants: the rays hit plants often (" + std::to_string(cross_hits) + ")");
    ok(nonblank >= 14, "plants: the outputs are not blank (" + std::to_string(nonblank) + " of 16 modes show more than two values)");
    // control: the same cart with one block's picture changed is seen by the comparison
    {
      const std::string m0 = repl(src, "const MODE: i64 = 0;", "const MODE: i64 = 13;");
      const std::string m1 = repl(m0, "...C....\n            ...C....\n            ..CCC...", "...C....\n            ...C....\n            ..EEE...");
      ec_vox_gpu_reset();
      const std::vector<uint8_t> A = picture(sg, 1, m1, 46, err), Bc = picture(sg, 0, m0, 46, err);
      int diff = 0;
      for (size_t i = 0; i < std::min(A.size(), Bc.size()); ++i) diff += A[i] != Bc[i];
      ok(diff > 200, "plants control: a changed texel is seen by the comparison (" + std::to_string(diff) + " differ)");
    }
  }
  // ---- 3c. vox_skin: the block's picture at every distance (walls, flat angles, loose and built blocks, three calms), the GPU against the CPU shader ----
  // Equal on every ray but the few where the GPU's u or v (fused multiply-add) lands on the other side of a texel's border: at most 0.3 % of the hits may differ.
  {
    const std::string src = rd("skin_view.ember");
    const char* what[6] = {"block", "colour", "light bits", "light", "side", "look"};
    for (const char* calm : {"0.25", "1.2", "3.0"}) {
      std::vector<uint8_t> G[6], C[6];
      for (int mode = 0; mode < 6; ++mode) {
        const std::string m = repl(repl(src, "const MODE: i64 = 0;", "const MODE: i64 = " + std::to_string(mode) + ";"), "const CALM: f32 = 1.2;", std::string("const CALM: f32 = ") + calm + ";");
        ec_vox_gpu_reset();
        G[mode] = picture(sg, 1, m, 46, err);
        C[mode] = picture(sg, 0, m, 46, err);
        ok(G[mode].size() == 23040 && C[mode].size() == 23040, std::string("skin: drawn both ways, ") + what[mode] + ", calm " + calm + " (" + err + ")");
        if (G[mode].size() != 23040 || C[mode].size() != 23040) { G[mode].assign(23040, 0); C[mode].assign(23040, 0); }
      }
      long hits = 0, diff = 0;
      std::set<int> lights;
      for (size_t i = 0; i < 23040; ++i) {
        if (G[0][i] == 0 && C[0][i] == 0) continue;
        ++hits;
        const bool same = G[0][i] == C[0][i] && G[4][i] == C[4][i] && G[1][i] == C[1][i] && G[2][i] == C[2][i] && G[3][i] == C[3][i] && G[5][i] == C[5][i];
        diff += !same;
        lights.insert(G[2][i] & 15);
      }
      std::printf("SKIN calm %s: %ld hits, %ld differ from the processor (%zu light values seen)\n", calm, hits, diff, lights.size());
      ok(hits > 8000, std::string("skin: the rays hit blocks often (calm ") + calm + ", " + std::to_string(hits) + ")");
      ok(diff * 1000 <= hits * 3, std::string("skin: the GPU's vox_skin equals the CPU's on all but 0.3 % of the hits (calm ") + calm + ", " + std::to_string(diff) + " of " + std::to_string(hits) + ")");
      ok(lights.size() >= 3, std::string("skin: the light bits vary (calm ") + calm + ")");
      if (std::string(calm) == "1.2") write_ppm(outdir, "skin_colour.gpu", G[1]);
    }
    // the sliding pictures (the blocks 5 to 8 and 10 of skin_view.ember) move with the frame: at ticks 46, 58 and 70 the chip draws the processor's colours, and the pictures
    // of the three ticks differ from each other (control: a look that did not slide would give three equal pictures)
    {
      // (calm 1.2 shows the picture and its half size, 4 and 9 what a block far away shows: size 2 and size 2 over two blocks; ticks 160 and 190 are past the eighth step, where a slide over one block would jump)
      for (const char* calm : {"1.2", "4.0", "9.0"}) {
        const std::string m = repl(repl(src, "const MODE: i64 = 0;", "const MODE: i64 = 1;"), "const CALM: f32 = 1.2;", std::string("const CALM: f32 = ") + calm + ";");
        std::vector<uint8_t> G[3], C[3]; long off = 0, moved = 0;
        const int ticks[3] = {46, std::string(calm) == "1.2" ? 58 : 160, std::string(calm) == "1.2" ? 70 : 190};
        for (int k = 0; k < 3; ++k) { ec_vox_gpu_reset(); G[k] = picture(sg, 1, m, ticks[k], err); C[k] = picture(sg, 0, m, ticks[k], err); }
        for (size_t i = 0; i < 23040; ++i) { for (int k = 0; k < 3; ++k) off += G[k].size() == 23040 && C[k].size() == 23040 && G[k][i] != C[k][i]; moved += G[0][i] != G[1][i] || G[1][i] != G[2][i]; }
        std::printf("SLIDE calm %s, chip against processor at three ticks: %ld pixels differ; %ld pixels move between the ticks\n", calm, off, moved);
        ok(off * 1000 <= 3 * 23040 * 3, std::string("slide: the chip's sliding pictures equal the processor's at three ticks, calm ") + calm + " (" + std::to_string(off) + " px differ)");
        ok(moved > 200, std::string("slide control: the pictures move with the clock, calm ") + calm + " (" + std::to_string(moved) + " px change between the ticks)");
      }
      // the speed (flags bits 16..19, ticks a texel; none: 12): with 3 the picture of tick t is the usual one of tick 4 t, on the chip and on the processor, at every distance. Control: at the same tick the two differ
      for (const char* calm : {"1.2", "9.0"}) {
        const std::string m = repl(repl(src, "const MODE: i64 = 0;", "const MODE: i64 = 1;"), "const CALM: f32 = 1.2;", std::string("const CALM: f32 = ") + calm + ";");
        std::string f = m; for (const char* q : {"36 * 256)", "37 * 256)", "38 * 256)", "39 * 256)", "41 * 256)"}) f = repl(f, q, std::string(q).substr(0, 8) + " + (3 << 16))");
        long off = 0, slow = 0, same = 0;
        for (int t : {40, 53}) {
          ec_vox_gpu_reset(); const std::vector<uint8_t> G = picture(sg, 1, f, t, err), C = picture(sg, 0, f, t, err), U = picture(sg, 0, m, t * 4, err), N = picture(sg, 0, m, t, err);
          ok(G.size() == 23040 && C.size() == 23040 && U.size() == 23040 && N.size() == 23040, std::string("slide speed: drawn both ways (") + err + ")");
          for (size_t i = 0; i < std::min({G.size(), C.size(), U.size(), N.size()}); ++i) { off += G[i] != C[i]; slow += C[i] != U[i]; same += C[i] != N[i]; }
        }
        std::printf("SLIDE speed 3, calm %s: chip against processor %ld px, against the usual speed at four times the tick %ld px, at the same tick %ld px\n", calm, off, slow, same);
        ok(off * 1000 <= 2 * 23040 * 3, std::string("slide speed: the chip's picture equals the processor's, calm ") + calm + " (" + std::to_string(off) + " px differ)");
        ok(slow == 0, std::string("slide speed: three ticks a texel is the usual picture of a tick four times as late, calm ") + calm + " (" + std::to_string(slow) + " px differ)");
        ok(same > 200, std::string("slide speed control: at the same tick it is another picture, calm ") + calm + " (" + std::to_string(same) + " px differ)");
      }
    }
    // control: the processor at another calm than the chip is seen by the comparison
    {
      const std::string m1 = repl(repl(src, "const MODE: i64 = 0;", "const MODE: i64 = 1;"), "const CALM: f32 = 1.2;", "const CALM: f32 = 0.4;");
      const std::string m0 = repl(src, "const MODE: i64 = 0;", "const MODE: i64 = 1;");
      ec_vox_gpu_reset();
      const std::vector<uint8_t> A = picture(sg, 1, m1, 46, err), Bc = picture(sg, 0, m0, 46, err);
      int diff = 0;
      for (size_t i = 0; i < std::min(A.size(), Bc.size()); ++i) diff += A[i] != Bc[i];
      ok(diff > 800, "skin control: another calm is seen by the comparison (" + std::to_string(diff) + " differ)");
    }
    // a calm of zero or less: the chip's sizes come from a shift of a signed word (0 for a negative number), the processor's must be the same; so must a calm too large for a whole number of 32 bits. Control: calm 1.2 is another picture.
    {
      std::vector<uint8_t> usual;
      for (const char* calm : {"1.2", "0.0", "0.0 - 1.3", "0.0 - 4000000.0", "4000000.0"}) {   // (the last two: thousandths beyond 32 bits)
        long hits = 0, diff = 0, other = 0;
        for (int mode = 1; mode <= 2; ++mode) {
          const std::string m = repl(repl(src, "const MODE: i64 = 0;", "const MODE: i64 = " + std::to_string(mode) + ";"), "const CALM: f32 = 1.2;", std::string("const CALM: f32 = ") + calm + ";");
          ec_vox_gpu_reset();
          std::vector<uint8_t> Gp = picture(sg, 1, m, 46, err), Cp = picture(sg, 0, m, 46, err);
          if (Gp.size() != 23040 || Cp.size() != 23040) { ok(false, std::string("skin: drawn both ways, calm ") + calm + " (" + err + ")"); continue; }
          if (mode == 1 && usual.empty()) usual = Cp;
          for (size_t i = 0; i < 23040; ++i) { hits += Gp[i] != 0 || Cp[i] != 0; diff += Gp[i] != Cp[i]; if (mode == 1) other += Cp[i] != usual[i]; }
        }
        std::printf("SKIN calm %s: %ld of %ld differ from the processor, %ld from calm 1.2\n", calm, diff, hits, other);
        if (std::string(calm) == "1.2") continue;
        ok(hits > 8000 && diff * 1000 <= hits * 3, std::string("skin: the GPU's vox_skin equals the CPU's at a calm of ") + calm + " (" + std::to_string(diff) + " of " + std::to_string(hits) + ")");
        ok(other > 800, std::string("skin control: calm ") + calm + " is another picture than calm 1.2 (" + std::to_string(other) + " differ)");
      }
    }
    // the processor's two ways to run the shader (the native JIT, and the interpreter the web module uses) draw the same picture (a native of more than four ints would trap in the interpreter)
    {
      const std::string m = repl(src, "const MODE: i64 = 0;", "const MODE: i64 = 1;");
      ec_set_backend(1); ec_vox_gpu_reset();
      const std::vector<uint8_t> interp = picture(sg, 0, m, 46, err);
      ec_set_backend(0); ec_vox_gpu_reset();
      const std::vector<uint8_t> jit = picture(sg, 0, m, 46, err);
      ok(interp.size() == 23040 && interp == jit, "skin: the interpreter and the native JIT draw the same vox_skin picture (" + err + ")");
    }
  }
  // ---- 3d. calm: a walk over a meadow of loose blocks, 24 pictures an 18/256 block apart. Pixels that go A, B, A in three pictures are blinking: the smaller pictures
  // of vox_skin (CALM 1.2, the game's) must not make the land blink more than 1.2 % of the pixels (measured on Cairnlight's meadow 0.92 %, today's single colour 0.42 %). Control: CALM 0.25.
  {
    const std::string src = rd("skin_walk.ember");
    auto blink = [&](const char* calm) {
      const std::string m = repl(src, "const CALM: f32 = 1.2;", std::string("const CALM: f32 = ") + calm + ";");
      std::vector<std::vector<uint8_t>> P;
      for (int k = 0; k < 24; ++k) { ec_vox_gpu_reset(); P.push_back(picture(sg, 1, m, 66 + k, err)); }
      long bl = 0, ch = 0;
      for (size_t k = 0; k + 2 < P.size(); ++k) {
        if (P[k].size() != 23040 || P[k + 1].size() != 23040 || P[k + 2].size() != 23040) { ok(false, "skin walk: a picture was drawn"); return -1.0; }
        for (size_t i = 0; i < 23040; ++i) if (P[k][i] != P[k + 1][i]) { ++ch; bl += P[k][i] == P[k + 2][i]; }
      }
      std::printf("SKIN WALK calm %s: %.3f %% of the pixels blink (A B A), %.2f %% change\n", calm, 100.0 * double(bl) / (22.0 * 23040), 100.0 * double(ch) / (22.0 * 23040));
      return 100.0 * double(bl) / (22.0 * 23040);
    };
    const double calm12 = blink("1.2"), calm04 = blink("0.25");
    ok(calm12 >= 0 && calm12 <= 1.2, "skin walk: at calm 1.2 at most 1.2 % of the pixels blink (" + std::to_string(calm12) + " %)");
    ok(calm04 > calm12 * 1.25, "skin walk control: calm 0.25 blinks more (" + std::to_string(calm04) + " % against " + std::to_string(calm12) + " %)");
  }
  // ---- 4. both world sizes: the 128 x 48 x 128 and the 256 x 64 x 256 (4 MB) ----
  for (int big = 0; big < 2; ++big) {
    const int SX = big ? 256 : 128, SY = big ? 64 : 48;
    std::string src = rd("big.ember");
    src = repl_all(repl_all(repl_all(src, "SX", std::to_string(SX)), "SY", std::to_string(SY)), "SZ", std::to_string(SX));
    const std::string tag = std::to_string(SX) + "x" + std::to_string(SY) + "x" + std::to_string(SX);
    const long long c0 = sg.vox_calls(), b0 = sg.vox_bytes();
    ec_vox_gpu_reset();
    sg.clear_programs();
    g_vox_budget = 1 << 30;
    const std::vector<uint8_t> G = picture(sg, 1, src, 3, err);
    const long long calls = sg.vox_calls() - c0, bytes = sg.vox_bytes() - b0;
    const std::vector<uint8_t> C = picture(sg, 0, src, 3, err);
    write_ppm(outdir, "vox_big_" + std::to_string(SX) + ".gpu", G); write_ppm(outdir, "vox_big_" + std::to_string(SX) + ".cpu", C);
    ok(G.size() == 23040 && C.size() == 23040, "vox world " + tag + ": drawn both ways (" + err + ")");
    const Diff d = compare_pics(G, C);
    std::printf("VOX_BIG %s: gpu vs cpu %d px differ; upload for the world: %lld calls, %lld bytes (rows %d)\n", tag.c_str(), d.total, calls, bytes, ec_vox_info(5));
    ok(d.total * 1000 <= 23040 * 5, "vox world " + tag + ": the GPU picture is the CPU picture (<= 0.5%)");
    ok(count_of(G, 11) + count_of(G, 10) > 500 && count_of(G, 9) + count_of(G, 10) > 500, "vox world " + tag + ": the picture shows ground and hills");
    // the world as the GPU holds it (the copy the next frame draws from)
    ec_shade_host(1);
    ok(load_src(src, 3), "vox world " + tag + ": loads again");
    exec_plan(sg, 1 << 30);
    ok(ec_vox_info(8) == 1 && copy_equals_world(sg, ec_vox_info(7)), "vox world " + tag + ": the copy drawn from equals the world byte for byte (" + std::to_string(ec_vox_info(5)) + " rows)");
    ec_shade_host(0);
    ok(ec_vox_info(1) == SX && ec_vox_info(2) == SY, "vox world " + tag + ": size as asked");
    // the same world at the budget the hosts use (512 KB a frame): how many frames until it is all there, and what that costs in all three copies
    {
      sg.clear_programs();
      ec_vox_gpu_reset();
      g_vox_budget = 512 * 1024;
      const long long fc0 = sg.vox_calls(), fb0 = sg.vox_bytes();
      ec_shade_host(1);
      ok(load_src(src), "vox world " + tag + ": loads for the budget run");
      std::vector<int> prog_of;
      int frames = 0, first_ready = -1;
      long long first_calls = 0, first_bytes = 0;
      for (int t = 0; t < 400 && frames < 400; ++t, ++frames) {
        ec_tick(0);
        Compared r;
        if (!draw_gpu(sg, prog_of, r, err, nullptr)) break;
        if (first_ready < 0 && ec_vox_info(8) == 1) { first_ready = frames + 1; first_calls = sg.vox_calls() - fc0; first_bytes = sg.vox_bytes() - fb0; }
        if (t >= 40 && ec_vox_info(8) == 1) break;
      }
      std::printf("VOX_BIG_BUDGET %s at 512 KB a frame: world ready after %d frames (%lld calls, %lld bytes); in all, after %d frames: %lld calls, %lld bytes\n", tag.c_str(), first_ready, first_calls, first_bytes, frames + 1,
                  sg.vox_calls() - fc0, sg.vox_bytes() - fb0);
      ec_shade_host(0);
      g_vox_budget = 1 << 30;
      ok(first_ready > 0 && first_ready <= (big ? 12 : 6), "vox world " + tag + ": ready within a few frames at the host's budget (" + std::to_string(first_ready) + ")");
    }
  }
}

// ------------------------------------------------------------------------------------------------------------------------------
// The fused pass (plan_GPU_SHADERS 7.3 D): the window's bytes with the fused pass equal those of the separate passes (shader, merge, P0), exactly.
struct WinRt {
  gl::Gles2* g = nullptr;
  unsigned tex = 0, fbo = 0;
  int w = 0, h = 0;
  bool make(gl::Gles2& gg, int w_, int h_) {
    g = &gg; w = w_; h = h_;
    g->ActiveTexture(gl::TEXTURE0);
    g->GenTextures(1, &tex);
    g->BindTexture(gl::TEXTURE_2D, tex);
    g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, (int)gl::NEAREST);
    g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, (int)gl::NEAREST);
    g->TexImage2D(gl::TEXTURE_2D, 0, (int)gl::RGBA, w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
    g->GenFramebuffers(1, &fbo);
    g->BindFramebuffer(gl::FRAMEBUFFER, fbo);
    g->FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, tex, 0);
    const bool done = g->CheckFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    g->BindFramebuffer(gl::FRAMEBUFFER, 0);
    return done;
  }
  void destroy() { if (fbo) g->DeleteFramebuffers(1, &fbo); if (tex) g->DeleteTextures(1, &tex); fbo = tex = 0; }
};

void fuse_tests(gl::Gles2& table, Egl& egl, ShaderGl& sg, const std::string& repo) {
  std::string err;
  DisplayGl dg;
  if (!dg.init(table, err)) { ok(false, "fused: the display starts (" + err + ")"); return; }
  if (void* f = egl.get_proc("glDrawBuffers")) sg.set_draw_buffers(reinterpret_cast<void (*)(int, const unsigned*)>(f));
  dg.set_p0_hook([&sg](unsigned lut, double level) { return sg.draw_fused(lut, level); });
  dg.set_force_bloom(true);
  WinRt win;
  if (!win.make(table, 480, 432)) { ok(false, "fused: the window target"); return; }
  struct Case { std::string file, from, to, from2, to2; };
  const std::string sd = repo + "/console/tests/shaders/", vd = repo + "/console/tests/shaders_vox/";
  const std::vector<Case> cases = {
      {sd + "plasma.ember", "", "", "", ""}, {sd + "ints.ember", "", "", "", ""}, {sd + "arrays.ember", "", "", "", ""}, {sd + "water.ember", "", "", "", ""}, {sd + "warp.ember", "", "", "", ""},
      {sd + "vox_smoke.ember", "", "", "", ""}, {vd + "sprites.ember", "", "", "", ""}, {vd + "sprites.ember", "global g_hud: i64 = 0;", "global g_hud: i64 = 1;", "rect(0, 0, 160, 144);", "rect(0, 0, 160, 14); rect(20, 100, 30, 20);"}, {vd + "view.ember", "", "", "", ""}, {vd + "view.ember", "let h: Hit = walk(vox, vox_pos(), d, 64.0);", "let h: Hit = vox_see(x, y, 64.0);", "", ""},
      // one call over a rectangle only (the fused pass takes these, too: outside the rectangle the picture holds plain colours)
      {sd + "plasma.ember", "shade(plasma);", "shade(20, 30, 100, 80, plasma);", "", ""}, {sd + "plasma.ember", "shade(plasma);", "shade(0, 0, 100, 60, plasma);", "", ""},
      // sprites with distances that cross the edge of the rectangle (the away planes are used; they never mark a pixel outside the one call)
      {vd + "sprites.ember", "shade(land);", "shade(30, 20, 100, 90, land);", "", ""}};
  int fused_cases = 0, compared = 0;
  bool err_done = false;
  for (const Case& cs : cases) {
    std::string src;
    if (!read_file(cs.file, src)) { ok(false, "fused: read " + cs.file); continue; }
    if (!cs.from.empty()) { bool f = false; src = repl(src, cs.from, cs.to, &f); if (!f) { ok(false, "fused: edit of " + cs.file); continue; } }
    if (!cs.from2.empty()) { bool f = false; src = repl(src, cs.from2, cs.to2, &f); if (!f) { ok(false, "fused: second edit of " + cs.file); continue; } }
    const std::string tag = cs.file.substr(cs.file.find_last_of('/') + 1) + (cs.from.empty() ? "" : cs.from.rfind("shade", 0) == 0 ? "+rect " + cs.to.substr(6, 14) : "+hud");
    ec_set_backend(0);
    if (!load_src(src)) { ok(false, "fused: " + tag + " loads"); continue; }
    ec_shade_host(1);
    for (int t = 0; t < 8; ++t) ec_tick(0);
    const uint8_t* disp = ec_display();
    if (ec_shade_count() != 1) { std::printf("FUSED %s: %d shade calls in the frame, skipped\n", tag.c_str(), ec_shade_count()); continue; }
    // each way draws the frame again from the same state; the display is fed as the host feeds it: set_override, draw with the core's picture
    auto window = [&](int mode, int level, bool pal_change, std::vector<uint8_t>& out, long long* fused_now, bool fx = true) -> bool {
      g_fuse_mode = mode;
      sg.clear_programs();
      std::vector<int> prog_of;
      Compared r;
      std::string e2;
      const long long f0 = sg.fused_frames();
      if (!draw_gpu(sg, prog_of, r, e2, nullptr)) { std::fprintf(stderr, "fused: %s: %s\n", tag.c_str(), e2.c_str()); return false; }
      uint8_t pal[64];
      std::memcpy(pal, ec_palette_rgba(), 64);
      dg.set_palette(pal, ec_palette_glow());
      dg.set_look(kPresets[kDefaultPreset], 0);
      if (pal_change) { for (int i = 0; i < 64; ++i) pal[i] = uint8_t(255 - pal[i]); dg.set_palette(pal, ec_palette_glow()); }   // taken over after the shader was prepared
      dg.set_override(sg.idx_tex(), sg.lvl_tex());
      DrawState st;
      st.level = level; st.plane = true; st.s = 3; st.fx = fx;
      dg.draw(st, ec_framebuffer(), ec_light_plane());
      dg.clear_border();
      dg.present(win.fbo, win.w, win.h, 0, 0, win.w, win.h, true);
      if (fused_now) *fused_now = sg.fused_frames() - f0;
      dg.set_override(0, 0);
      return dg.read_pixels(win.fbo, 0, 0, win.w, win.h, out);
    };
    for (int variant = 0; variant < 3; ++variant) {
      const int level = variant == 1 ? 40 : (disp ? std::max(0, std::min(100, int(disp[1]))) : 100);
      const bool pc = variant == 2;
      std::vector<uint8_t> O, A, B;
      long long fo = 0, fa = 0, fb = 0;
      if (!window(0, level, pc, O, &fo) || !window(1, level, pc, A, &fa) || !window(2, level, pc, B, &fb)) { ok(false, "fused: " + tag + ": a window was not made"); continue; }
      const bool eq_oa = O == A, eq_ob = O == B;
      int ndiff = 0;
      for (size_t i = 0; i < B.size() && i < O.size(); ++i) ndiff += B[i] != O[i];
      std::printf("FUSED %s level=%d%s: separate=%lld u_fuse0=%lld fused=%lld frames fused; window bytes: u_fuse 0 %s, fused %s (%d differ)\n", tag.c_str(), level, pc ? " palette changed in the frame" : "", fo, fa, fb,
                  eq_oa ? "equal" : "DIFFER", eq_ob ? "equal" : "DIFFER", ndiff);
      ok(eq_oa, "fused: " + tag + ": the new main with u_fuse 0 draws the old window");
      ok(eq_ob, "fused: " + tag + ": the fused pass draws the window of the separate passes, byte for byte");
      if (fb > 0) { ++fused_cases; ok(fo == 0 && fa == 0, "fused: " + tag + ": the other ways did not fuse"); }
      {   // with a halo the display makes the cells itself, beside the emission; without one (the flat look) the window shows the cells the fused pass made
        std::vector<uint8_t> F0, F1, F2;
        long long n0 = 0, n1 = 0;
        ok(window(0, level, pc, F0, &n0, false) && window(2, level, pc, F1, &n1, false) && F0 == F1 && n0 == 0 && n1 == fb && F0 != O, "fused: " + tag + ": the same in the flat look");
        if (fb > 0 && variant == 0) ok(window(2, level, true, F2, nullptr, false) && F2 != F0, "fused control: " + tag + ": other cells are seen in the flat look");
      }
      ++compared;
      if (variant == 0 && fb > 0) {   // control: the comparison sees a backlight that differs
        std::vector<uint8_t> D;
        if (window(2, level, true, D, nullptr)) ok(D != O, "fused control: " + tag + ": a palette taken over in the frame is seen by the comparison");
      }
      if (variant == 0 && fb > 0 && !err_done) {   // a GL error in the fused pass: it is not tried again every frame (the display drew from the frame before), and the plain pass draws
        err_done = true;
        std::vector<uint8_t> E1, E2, E3;
        long long f1 = -1, f2 = -1, f3 = -1;
        sg.test_force_fused_error(true);
        const bool w1 = window(2, level, false, E1, &f1);
        sg.test_force_fused_error(false);   // (the driver is fine again from here on, but a pass that failed stays off)
        const bool failed = sg.fuse_failed();
        const bool w2 = window(2, level, false, E2, &f2);
        ok(w1 && w2 && f1 == 0 && failed && f2 == 0 && sg.fuse_failed(), "fused error: one GL error turns the fused pass off, it is not tried again (" + std::to_string(f1) + ", " + std::to_string(f2) + " fused frames)");
        ok(w2 && E2 == O, "fused error: the frame after the error is the separate passes' window");
        sg.test_clear_fuse_failed();   // the context is made again: the fused pass is back
        const bool w3 = window(2, level, false, E3, &f3);
        ok(w3 && f3 > 0 && E3 == O, "fused error: after the failure is cleared the fused pass draws again and the same window (" + std::to_string(f3) + ")");
        // clear_programs() must drop any prepared pending fused pass so draw_fused() cannot index into empty progs_.
        g_fuse_mode = 2;
        std::vector<int> cp_prog_of;
        Compared cp_r;
        std::string cp_err;
        const bool cp_ok = draw_gpu(sg, cp_prog_of, cp_r, cp_err, nullptr);
        const bool had_pending = sg.fused_pending();
        sg.clear_programs();
        const bool still_pending = sg.fused_pending();
        const unsigned fused_after_clear = sg.draw_fused(1, double(level));
        ok(cp_ok && had_pending && !still_pending && fused_after_clear == 0,
           "clear_programs: resets a pending fused pass (had=" + std::to_string(had_pending) +
           " after=" + std::to_string(still_pending) + " tex=" + std::to_string(fused_after_clear) + ")");
      }
    }
    ec_shade_host(0);
  }
  g_fuse_mode = 0;
  ok(compared > 0 && fused_cases > 0, "fused: at least one cart drew through the fused pass (" + std::to_string(fused_cases) + " of " + std::to_string(compared) + " cart-variants)");
  win.destroy();
  dg.destroy();
}

}  // namespace

// ------------------------------------------------------------------------------------------------------------------------------
// Saved programs (plan_GPU_SHADERS 10.2, B1): a second start builds nothing, a cut or flipped file is refused, another driver/build key
// does not find the file, and the picture is the same each way.
void program_cache_tests(gl::Gles2& table, const std::string& repo) {
  namespace fs = std::filesystem;
  char tmpl[] = "/tmp/ember_spcache_XXXXXX";
  if (!mkdtemp(tmpl)) { ok(false, "saved programs: a scratch folder"); return; }
  const std::string dir = tmpl;
  auto files = [&]() { std::vector<std::string> v; for (auto& e : fs::directory_iterator(dir)) v.push_back(e.path().string()); std::sort(v.begin(), v.end()); return v; };
  struct Run { bool good = false; ShaderGl::CacheStats st; std::vector<uint8_t> idx; };
  auto run_cart = [&](const std::string& path, const std::string& build, const std::string& cache_dir) {
    Run r;
    ShaderGl g;
    std::string err;
    if (!g.init(table, err)) return r;
    if (!cache_dir.empty()) { g.set_program_cache(cache_dir); g.test_driver_id(build); }
    std::string src;
    if (!read_file(path, src)) return r;
    char* buf = ec_src_buffer(int(src.size()));
    std::memcpy(buf, src.data(), src.size());
    if (ec_load(int(src.size()), 1) < 0) return r;
    ec_shade_host(1);
    for (int t = 0; t < 4; ++t) ec_tick(0);
    std::vector<int> prog_of;
    Compared c;
    r.good = draw_gpu(g, prog_of, c, err, nullptr);
    r.st = g.cache_stats();
    r.idx = c.gpu_idx;
    g.destroy();
    return r;
  };
  const std::string cart = repo + "/console/tests/shaders/ints.ember";
  const Run none = run_cart(cart, "b1", "");
  const Run first = run_cart(cart, "b1", dir);
  ok(none.good && first.good, "saved programs: the cart draws");
  if (first.st.built == 0 && first.st.loaded == 0) { std::printf("SHADER_GL program cache: SKIP (the driver has no program binaries)\n"); }
  else {
    ok(first.st.built >= 1 && first.st.stored == first.st.built && first.st.loaded == 0, "saved programs: the first start builds and writes");
    ok(int(files().size()) == first.st.stored, "saved programs: one file for each program");
    const Run second = run_cart(cart, "b1", dir);
    std::printf("SHADER_GL program cache: first built %d in %.1f ms, second loaded %d in %.1f ms (built %d)\n", first.st.built, first.st.build_ms, second.st.loaded, second.st.load_ms, second.st.built);
    ok(second.st.built == 0 && second.st.loaded == first.st.stored, "saved programs: the second start builds nothing");
    ok(second.idx == none.idx && first.idx == none.idx, "saved programs: the same picture built, written and loaded");
    const std::vector<std::string> fl = files();   // before the other build writes its own: which file a folder lists first differs from system to system
    // the control: another build (or driver) is another key, so nothing is found
    const Run other = run_cart(cart, "b2", dir);
    ok(other.st.loaded == 0 && other.st.built >= 1, "saved programs control: another driver finds nothing");
    ok(other.idx == none.idx, "saved programs: another driver, the same picture");
    // a changed text: another cart's programs are not found under the first cart's key (their texts differ)
    {
      const std::string cart2 = repo + "/console/tests/shaders/plasma.ember";
      const Run base2 = run_cart(cart2, "", "");
      const Run text = run_cart(cart2, "b1", dir);
      ok(base2.good && text.good && text.st.loaded == 0 && text.st.built >= 1, "saved programs control: a changed text finds nothing");
      ok(text.idx == base2.idx, "saved programs: a changed text, the same picture as built without the cache");
    }
    // the real driver strings (no override) make their own key; the same real key finds its files the next time
    {
      const Run real1 = run_cart(cart, "", dir);
      const Run real2 = run_cart(cart, "", dir);
      ok(real1.st.loaded == 0 && real2.st.built == 0 && real2.st.loaded == real1.st.stored && real2.idx == none.idx, "saved programs: the real driver strings key the files, and a second start loads them");
    }
    // a cut file, then a flipped byte, then a longer file, then an empty one: each refused, built again, same picture
    const std::string victim = fl[0];
    std::vector<uint8_t> orig;
    { std::ifstream in(victim, std::ios::binary); orig.assign(std::istreambuf_iterator<char>(in), {}); }
    auto put = [&](const std::vector<uint8_t>& d) { std::ofstream o(victim, std::ios::binary | std::ios::trunc); o.write((const char*)d.data(), (std::streamsize)d.size()); };
    std::vector<std::vector<uint8_t>> bad;
    bad.push_back(std::vector<uint8_t>(orig.begin(), orig.begin() + (std::ptrdiff_t)orig.size() / 2));
    { auto f = orig; f[f.size() - 5] ^= 0x10; bad.push_back(f); }
    { auto f = orig; f.push_back(0); bad.push_back(f); }
    bad.push_back({});
    int n = 0;
    for (const auto& b : bad) {
      put(b);
      const Run r = run_cart(cart, "b1", dir);
      ok(r.good && r.st.built >= 1 && r.idx == none.idx, "saved programs: a bad file (" + std::to_string(n) + ") is built again with the same picture");
      ++n;
    }
    // the cap: a small cap keeps the folder under it, oldest first
    ProgramCache pc;
    pc.set_dir(dir);
    pc.set_cap(orig.size() + 100);
    for (int i = 0; i < 4; ++i) pc.store(ProgramCache::Key{uint64_t(i + 1), 7}, "test driver", 1, orig.data(), orig.size() / 2);
    uint64_t total = 0;
    for (const std::string& f : files()) total += fs::file_size(f);
    ok(total <= orig.size() + 100, "saved programs: the folder stays under its cap");
    ok(!fs::exists(dir + "/" + ProgramCache::name_of(ProgramCache::Key{1, 7})) && fs::exists(dir + "/" + ProgramCache::name_of(ProgramCache::Key{4, 7})), "saved programs: the oldest go first");
  }
  for (const std::string& f : files()) fs::remove(f);
  fs::remove(dir);

  // The display's own programs (DisplayGl::set_program_cache before init): the first start builds and writes, the second loads every one, a flipped file is
  // refused and rebuilt, and another build key finds nothing.
  char tmpl2[] = "/tmp/ember_dpcache_XXXXXX";
  if (!mkdtemp(tmpl2)) { ok(false, "display saved programs: a scratch folder"); return; }
  const std::string dir2 = tmpl2;
  auto files2 = [&]() { std::vector<std::string> v; for (auto& e : fs::directory_iterator(dir2)) v.push_back(e.path().string()); std::sort(v.begin(), v.end()); return v; };
  auto start = [&](const std::string& build, const std::string& cache_dir, DisplayGl::CacheStats& st) {
    DisplayGl d;
    std::string err;
    if (!cache_dir.empty()) { d.set_program_cache(cache_dir); d.test_driver_id(build); }
    const bool up = d.init(table, err);
    st = d.cache_stats();
    d.destroy();
    return up;
  };
  DisplayGl::CacheStats s0, s1, s2, s3, s4;
  ok(start("d1", "", s0), "display saved programs: starts with no cache");
  if (s0.built == 0 && !start("d1", dir2, s1)) { ok(false, "display saved programs: starts with a cache"); }
  else if (s0.built == 0 && s1.built == 0 && s1.loaded == 0) { std::printf("SHADER_GL display program cache: SKIP (the driver has no program binaries)\n"); }
  else {
    ok(s1.built == 6 && s1.stored == 6 && s1.loaded == 0, "display saved programs: the first start builds and writes the six");
    ok(int(files2().size()) == 6, "display saved programs: one file for each program");
    ok(start("d1", dir2, s2) && s2.loaded == 6 && s2.built == 0, "display saved programs: the second start loads all six and builds none");
    const std::string victim = files2()[0];   // before another build writes its own files
    std::vector<uint8_t> orig;
    { std::ifstream in(victim, std::ios::binary); orig.assign(std::istreambuf_iterator<char>(in), {}); }
    orig[orig.size() - 5] ^= 0x10;
    { std::ofstream o(victim, std::ios::binary | std::ios::trunc); o.write((const char*)orig.data(), (std::streamsize)orig.size()); }
    ok(start("d1", dir2, s4) && s4.built >= 1 && s4.loaded + s4.built == 6, "display saved programs: a flipped file is refused and that program is built again");
    ok(start("d2", dir2, s3) && s3.loaded == 0 && s3.built == 6, "display saved programs control: another driver finds nothing");
  }
  for (const std::string& f : files2()) fs::remove(f);
  fs::remove(dir2);
}


// ------------------------------------------------------------------------------------------------------------------------------
// The run time limit (plan_GPU_SHADERS 10.1, B3): hostile shaders of our own. The compile side refuses what cannot be drawn in time (with the
// line, at once); the run side lets nothing hold the machine: fences tell, the steps are taken, the marker is written and read.
// The judgement of a picture goes by numbers of the test, not by the clock of a machine that may be busy: the pace reads a clock that only the test moves (g_vnow), a picture takes
// the time the test gives it (the chip's), a build takes the time of g_link_ms, a pause the time of away_ms. What is measured is still what the pace makes of the fences it
// reads from the real driver; only the time is not real.
void (EMBER_GLAPI* g_real_link)(gl::GLuint) = nullptr;
gl::GLenum (EMBER_GLAPI* g_real_wait)(gl::GLsync, gl::GLbitfield, gl::GLuint64) = nullptr;
double g_link_ms = 0;                                             // how long a driver takes for a program at least (Mesa's is quick, a handheld's takes seconds)
double g_vnow = 0;                                                // the pace's clock, in ms
unsigned long long g_wait_ns_max = 0;                             // the longest wait any fence call was given
double vclock() { return g_vnow; }
void EMBER_GLAPI slow_link(gl::GLuint p) { g_real_link(p); g_vnow += g_link_ms; }
gl::GLenum EMBER_GLAPI no_wait(gl::GLsync, gl::GLbitfield, gl::GLuint64) { return 0; }
bool g_test_waits = false;                                        // the test itself waits for the chip (so that a look finds it done); that is not the host's wait
gl::GLenum EMBER_GLAPI counting_wait(gl::GLsync s, gl::GLbitfield f, gl::GLuint64 t) { if (t > g_wait_ns_max && !g_test_waits) g_wait_ns_max = t; return g_real_wait(s, f, t); }
void hostile_tests(gl::Gles2& table0, const std::string& repo) {
  gl::Gles2 table = table0;
  g_real_link = table0.LinkProgram; table.LinkProgram = slow_link;
  g_real_wait = table0.ClientWaitSync; table.ClientWaitSync = counting_wait; g_wait_ns_max = 0;
  namespace fs = std::filesystem;
  const std::string hd = repo + "/console/tests/shaders_hostile/";
  // 1. refused at load, in plain words with the line, fast
  for (const char* n : {"endless", "huge_loop", "deep_walk"}) {
    std::string src;
    if (!read_file(hd + n + std::string(".ember"), src)) { ok(false, std::string("hostile: read ") + n); continue; }
    char* buf = ec_src_buffer(int(src.size()));
    std::memcpy(buf, src.data(), src.size());
    const double t0 = now_ms();
    const int rc = ec_load(int(src.size()), 1);
    const double ms = now_ms() - t0;   // (told, not judged: the refusal is a fact of the text, whatever the machine is doing)
    const std::string diag = rc < 0 ? ec_diag_ptr() : "";
    ok(rc < 0 && diag.find("the limit is") != std::string::npos, std::string("hostile: ") + n + " is refused with the limit named");
    std::printf("SHADER_GL hostile %s: refused in %.0f ms: %s", n, ms, diag.substr(0, diag.find('\n') == std::string::npos ? diag.size() : diag.find('\n') + 1).c_str());
    if (diag.find('\n') == std::string::npos) std::printf("\n");
  }
  char tmpl[] = "/tmp/ember_pace_gl_XXXXXX";
  if (!mkdtemp(tmpl)) { ok(false, "hostile: a scratch folder"); return; }
  const std::string dir = tmpl;
  struct Res { double max_ms = 0; int pictures = 0; bool loaded = false; int skipped = 0, level = 0, off = 0, drawn = 0; double max_call_ms = 0; ShaderPace::State st = ShaderPace::kNew; };
  bool judge_all = false;                                         // the control: builds, pauses and slow ticks counted as the chip's, as it was
  double away_ms = 0; int away_from = 0, away_every = 1;          // the host does something else for away_ms after a picture (a slow tick, a land being made, a menu, a pause)
  // chip_ms: what the chip takes for a picture of this cart (the pace's clock is moved by it)
  auto run = [&](const std::string& cart, bool pace, const std::string& key, int frames, const ShaderPace::Limits& lim = ShaderPace::Limits(), double chip_ms = 3.0) {
    Res r;
    ShaderGl g;
    std::string err;
    if (!g.init(table, err)) return r;
    g.test_judge_all(judge_all);
    g.test_clock(vclock);
    g_vnow = 1000.0;
    std::string src;
    if (!read_file(cart, src)) return r;
    char* buf = ec_src_buffer(int(src.size()));
    std::memcpy(buf, src.data(), src.size());
    if (ec_load(int(src.size()), 1) < 0) return r;
    r.loaded = true;
    if (pace) g.pace_start(dir, key, lim);
    ec_shade_host(1);
    std::vector<int> prog_of;
    const int old_mode = g_fuse_mode;
    g_fuse_mode = 1;   // no read-back: the host never waits for the chip
    for (int f = 0; f < frames; ++f) {
      ec_tick(0);
      Compared c;
      std::string e;
      const double t0 = now_ms();
      const bool good = draw_gpu(g, prog_of, c, e, nullptr);
      if (pace) g.pace_frame_end();
      r.max_call_ms = std::max(r.max_call_ms, now_ms() - t0);
      if (good) ++r.drawn; else ++r.off;
      g_vnow += chip_ms;
      // the host looks until the fence it asked for is done (real time, as long as the driver needs; the pace's clock stands still meanwhile)
      auto settle = [&]() { for (int w = 0; pace && g.pace_waiting() && w < 20000; ++w) { g.pace_poll(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); } };
      if (away_ms > 0 && f >= away_from && (f - away_from) % away_every == 0) {
        // the host turns to something else at once, the chip is done at once, and the host looks again after away_ms
        if (pace) { g.test_hold_fence(true); g.pace_leave(); }
        g_vnow += away_ms;
        if (pace) { g_test_waits = true; g.test_finish_fence(); g_test_waits = false; g.test_hold_fence(false); settle(); }
        continue;
      }
      settle();
    }
    g_fuse_mode = old_mode;
    g.test_clock(nullptr);
    if (pace) { r.skipped = g.pace_skipped(); r.level = g.pace().level(); r.st = g.pace().state(); r.max_ms = g.pace().max_ms(); r.pictures = g.pace().pictures(); }
    g.pace_stop();
    g.destroy();
    return r;
  };
  // 2. an honest cart is never slowed: 60 pictures make it good, the marker goes, the record stays
  const std::string honest = repo + "/console/tests/shaders/plasma.ember";
  const Res h = run(honest, true, "honest", 90);
  std::printf("SHADER_GL pace honest plasma: state %d level %d skipped %d drawn %d max call %.1f ms\n", int(h.st), h.level, h.skipped, h.drawn, h.max_call_ms);
  ok(h.loaded && h.skipped == 0 && h.level == 0 && h.off == 0, "pace: an honest shader keeps every picture and every pixel");
  ok(h.st == ShaderPace::kGood && !fs::exists(dir + "/shader.booting"), "pace: 60 good pictures, the marker is away");
  { ShaderGuard g; g.init(dir); ok(g.known_good("x") == false, "pace: the record is per key"); }
  // 2b. time that is not the chip's. The pictures are quick in each case, so none may be left out and the shaders stay on; the control counts it all, as it was.
  {
    // a driver that takes long to build a program: the walk's programs in the first picture, and one more when stairs come into view at tick 25
    const std::string late = repo + "/console/tests/shaders_vox/late_shape.ember";
    ShaderPace::Limits lim; lim.slow_ms = 200.0; lim.bad_ms = 400.0;
    auto both = [&](const char* what, const std::string& cart, int frames) {
      judge_all = false; const Res a = run(cart, true, what, frames, lim);
      judge_all = true; const Res b = run(cart, true, std::string(what) + " control", frames, lim); judge_all = false;
      std::printf("SHADER_GL pace %s: skipped %d level %d off %d, slowest judged picture %.0f ms; control (all of it counted): skipped %d level %d off %d\n", what, a.skipped, a.level, a.off, a.max_ms, b.skipped, b.level, b.off);
      ok(a.loaded && a.pictures > 10 && a.skipped == 0 && a.level == 0 && a.off == 0, std::string("pace: ") + what + ": no picture is left out and the shaders stay on");
      ok(b.skipped > 0 && b.off > 0, std::string("pace control: ") + what + ": counted as the chip's, pictures are left out and the shaders go off");
    };
    g_link_ms = 500.0; both("a driver that builds slowly", late, 60); g_link_ms = 0;
    away_ms = 500.0; away_from = 5; away_every = 16; both("a pause or a slow tick between two pictures", honest, 60); away_ms = 0;
  }
  // 3. a heavy cart (eight passes): the pace steps down, no call takes long, the CPU is never waiting for the chip
  const std::string heavy = hd + "many_passes.ember";
  const Res base = run(heavy, false, "", 12);
  // (Mesa's rasteriser on one thread draws this in 25 ms, not in 40: the limits are scaled so that it stands in for a slow chip)
  ShaderPace::Limits scaled;
  scaled.slow_ms = 15.0;
  const Res hv = run(heavy, true, "heavy", 60, scaled, 25.0);
  ShaderPace::Limits worse;
  worse.slow_ms = 10.0; worse.bad_ms = 20.0;
  const Res bd = run(heavy, true, "bad", 30, worse, 25.0);
  std::printf("SHADER_GL pace hostile one picture over the bad limit: %d pictures drawn of 30, then off (%d calls refused), state %d\n", bd.drawn, bd.off, int(bd.st));
  ok(bd.off > 0 && bd.drawn <= 4, "pace: a picture over the bad limit twice: off for this run, after at most a few pictures");
  std::printf("SHADER_GL pace hostile many_passes: %d pictures timed, slowest %.0f ms, state %d level %d skipped %d of %d, max call %.1f ms (no pace: skipped %d, max call %.1f ms)\n", hv.pictures, hv.max_ms, int(hv.st), hv.level, hv.skipped, 60, hv.max_call_ms, base.skipped, base.max_call_ms);
  ok(hv.loaded && hv.skipped > 0 && hv.level >= 1, "pace: a heavy cart is slowed (steps taken, pictures skipped)");
  ok(base.skipped == 0, "pace control: without the pace nothing is skipped");
  ok(g_wait_ns_max == 0, "pace: no call of the host waits for the chip (every fence is looked at with no wait)");
  { auto keep = g_real_wait; g_real_wait = no_wait; counting_wait(nullptr, 0, 5000000000ull); const bool seen = g_wait_ns_max == 5000000000ull; g_real_wait = keep; g_wait_ns_max = 0; ok(seen, "pace control: the wait counter sees a call that would wait"); }
  // 4. the machine stopped in a run with the marker: the next start has the cart locked (the graphics off), TRY AGAIN lifts it
  { ShaderGuard g; g.init(dir); g.arm("stopped"); }
  {
    ShaderGuard g;
    g.init(dir);
    ok(g.locked("stopped") && g.stale_key() == "stopped", "pace: a marker left behind locks that key at the next start");
    g.try_again("stopped");
    ok(!g.locked("stopped"), "pace: TRY AGAIN lifts it");
  }
  for (const auto& e : fs::directory_iterator(dir)) fs::remove(e.path());
  fs::remove(dir);
}


// ------------------------------------------------------------------------------------------------------------------------------
// vox_see (RAYS.md steps 1 and 2): the engine's walk in a pass of its own, then the colours. The same view as vox_tests, each pixel asking
// `vox_see(x, y, 64.0)` in place of `walk(vox, vox_pos(), vox_ray(x, y), 64.0)`: the chip's picture has to be the walk's picture, the processor's too.
void aim_rest(ShaderGl& sg);
void see_tests(ShaderGl& sg, const std::string& repo) {
  std::string err;
  std::string src;
  if (!read_file(repo + "/console/tests/shaders_vox/view.ember", src)) { ok(false, "vox_see: read view.ember"); return; }
  const std::string walk_line = "let h: Hit = walk(vox, vox_pos(), d, 64.0);";
  bool found = false;
  const std::string see_src = repl(src, walk_line, "let h: Hit = vox_see(x, y, 64.0);", &found);
  ok(found, "vox_see: the line to change is in view.ember");
  struct Pose { const char* name; const char* cam; };
  const Pose poses[] = {{"as the view", "vox_cam(16 * 256, 7 * 256, 3 * 256);"}, {"outside the world", "vox_cam(0 - 5 * 256, 7 * 256, 3 * 256);"},
                        {"inside the ground", "vox_cam(16 * 256, 1 * 256, 3 * 256);"}, {"high above", "vox_cam(16 * 256, 20 * 256, 3 * 256);"},
                        {"beside a pillar", "vox_cam(12 * 256, 6 * 256, 12 * 256);"}};
  auto with_cam = [&](const std::string& base, const char* cam) { return repl(base, "vox_cam(16 * 256, 7 * 256, 3 * 256);", cam); };
  for (int aim = 0; aim <= 2; ++aim) {   // 0 the walk from the eye, 1 the processor's aim table, 2 the chip's own coarse start (a pass of 20 x 18)
    ec_vox_aim(aim == 1);
    if (aim == 2) sg.set_chip_aim(&ec_aim_glsl, &ec_see_glsl_aimed);
    for (const Pose& p : poses) {
      const std::string a = with_cam(see_src, p.cam), w = with_cam(src, p.cam);
      const std::vector<uint8_t> G = picture(sg, 1, a, 3, err), C = picture(sg, 0, a, 3, err), Wg = picture(sg, 1, repl(w, walk_line, "let h: Hit = walk(vox, vox_pos(), vox_ray(x, y), 64.0);"), 3, err), Wc = picture(sg, 0, repl(w, walk_line, "let h: Hit = walk(vox, vox_pos(), vox_ray(x, y), 64.0);"), 3, err);
      ok(G.size() == 23040 && C.size() == 23040 && Wg.size() == 23040 && Wc.size() == 23040, std::string("vox_see ") + p.name + ": the pictures were made (" + err + ")");
      const Diff gc = compare_pics(C, G), gw = compare_pics(Wg, G), cw = compare_pics(Wc, C);
      std::printf("VOX_SEE aim %d %s: chip vs processor %d px, chip vs the chip's walk %d, processor vs the processor's walk %d\n", aim, p.name, gc.total, gw.total, cw.total);
      ok(gc.total * 1000 <= 23040 * 5, std::string("vox_see ") + p.name + (aim ? " (aim on)" : "") + ": the chip's picture is the processor's (<= 0.5%): " + std::to_string(gc.total));
      ok(aim ? gw.total * 1000 <= 23040 * 5 : gw.total == 0, std::string("vox_see ") + p.name + (aim ? " (aim on)" : "") + ": the same picture as the chip's own walk" + (aim ? " (<= 0.5%)" : ", to the pixel"));
      ok(aim ? cw.total * 1000 <= 23040 * 5 : cw.total == 0, std::string("vox_see ") + p.name + (aim ? " (aim on)" : "") + ": the processor's picture is its walk's" + (aim ? " (<= 0.5%)" : ", to the pixel"));
    }
  }
  ec_vox_aim(0);
  aim_rest(sg);
  // two calls in a frame draw the pass twice: the picture stays
  {
    const std::string two = repl(see_src, "shade(land);", "shade(land); shade(land);");
    const std::vector<uint8_t> T = picture(sg, 1, two, 3, err), O = picture(sg, 1, see_src, 3, err);
    ok(T.size() == 23040 && O.size() == 23040 && compare_pics(O, T).total == 0, "vox_see: two calls in a frame give the picture of one");
  }
  // two calls of different shaders with the same camera share one walk pass (the pass is the whole screen's walk, whatever the call's rectangle)
  {
    const size_t at = see_src.find("@shader\nfn land(");
    bool f = at != std::string::npos;
    std::string two = f ? see_src.substr(0, at) : see_src;
    if (f) {
      const size_t end = see_src.find("\n}\n", at);
      const std::string body = see_src.substr(at, end - at + 3);
      std::string copy = body; copy.replace(copy.find("fn land("), 8, "fn land2(");
      two += copy + see_src.substr(at);
      two = repl(two, "shade(land);", "shade(land); shade(0, 0, 80, 144, land2);");
    }
    sg.set_see_skip(true);
    const long long dr0 = sg.see_draws(), sk0 = sg.see_skips();
    const std::vector<uint8_t> T = picture(sg, 1, two, 3, err), O = picture(sg, 1, see_src, 3, err);
    ok(f && ec_shade_count() >= 1, "vox_see sharing: the two-shader cart was made");
    (void)dr0; (void)sk0;
    // (picture() draws once: the counters tell how that one picture's two calls went)
    sg.clear_programs();
    ec_shade_host(1);
    if (f && load_src(two, 3)) {
      std::vector<int> prog_of; Compared c;
      const long long d1 = sg.see_draws(), s1 = sg.see_skips();
      const bool drew = draw_gpu(sg, prog_of, c, err, nullptr);
      ok(drew && ec_shade_count() == 2, "vox_see sharing: the picture has two calls (" + std::to_string(ec_shade_count()) + ")");
      ok(sg.see_draws() - d1 == 1 && sg.see_skips() - s1 == 1, "vox_see sharing: two calls with the same camera draw the walk pass once (drawn " + std::to_string(sg.see_draws() - d1) + ", shared " + std::to_string(sg.see_skips() - s1) + ")");
      ok(c.gpu_idx.size() == 23040 && compare_pics(O, c.gpu_idx).total == 0, "vox_see sharing: the picture is the one of a single call");
    }
    ec_shade_host(0);
    (void)T;
  }
  // the fallback: where the context cannot draw into RG32UI, the shader walks itself (ec_shader_see(0) before the cart loads): the same picture
  {
    const std::vector<uint8_t> A = picture(sg, 1, see_src, 3, err);
    ec_shader_see(0);
    const std::vector<uint8_t> B = picture(sg, 1, see_src, 3, err);
    ec_shader_see(1);
    ok(A.size() == 23040 && B.size() == 23040 && compare_pics(A, B).total == 0, "vox_see: without the walk pass (the one program) the picture is the same");
    ok(sg.see_ok(), "vox_see: this context can draw the walk pass");
  }
  // controls: the comparison can fail. A camera one block aside, and the pass drawn from a world one block moved, are different pictures
  {
    const std::vector<uint8_t> A = picture(sg, 1, see_src, 3, err), M = picture(sg, 1, with_cam(see_src, "vox_cam(17 * 256, 7 * 256, 3 * 256);"), 3, err);
    ok(compare_pics(A, M).total > 23040 / 20, "vox_see control: a camera one block aside is seen by the comparison");
    const std::vector<uint8_t> P = picture(sg, 1, repl(see_src, "vox_box(14 | (4 << 8) | (14 << 16), 16 | (9 << 8) | (16 << 16), 2, 0 - 1);", "vox_box(15 | (4 << 8) | (14 << 16), 17 | (9 << 8) | (16 << 16), 2, 0 - 1);"), 3, err);
    ok(compare_pics(A, P).total > 100, "vox_see control: a pillar one block aside is seen by the comparison");
  }
}


// The walk pass is drawn again only when something it reads changed (J14), and costs few driver calls when it is drawn.
static long long g_n_u1f = 0, g_n_u1fv = 0;
static void (EMBER_GLAPI* g_real_u1f)(gl::GLint, gl::GLfloat) = nullptr;
static void (EMBER_GLAPI* g_real_u1fv)(gl::GLint, gl::GLsizei, const gl::GLfloat*) = nullptr;
static void EMBER_GLAPI count_u1f(gl::GLint l, gl::GLfloat v) { ++g_n_u1f; g_real_u1f(l, v); }
static void EMBER_GLAPI count_u1fv(gl::GLint l, gl::GLsizei n, const gl::GLfloat* v) { ++g_n_u1fv; g_real_u1fv(l, n, v); }
void see_skip_tests(ShaderGl& sgm, const std::string& repo) {
  std::string src, err;
  if (!read_file(repo + "/console/tests/shaders_vox/view.ember", src)) { ok(false, "vox_see skip: read view.ember"); return; }
  bool f1 = false, f2 = false, f3 = false;
  std::string t = repl(src, "let h: Hit = walk(vox, vox_pos(), d, 64.0);", "let h: Hit = vox_see(x, y, 64.0);", &f1);
  t = repl(t, "global g_cpu: i64 = 0;", "global g_cpu: i64 = 0;\nglobal g_n: i64 = 0;", &f2);
  t = repl(t, "    vox_cam(16 * 256, 7 * 256, 3 * 256);\n    vox_look(60, 0 - 120, 40, 0);\n",
           "    g_n += 1;\n    if (g_n == 5) { vox_box(15 | (4 << 8) | (9 << 16), 17 | (8 << 8) | (10 << 16), 3, 0 - 1); }\n"
           "    vox_cam(16 * 256 + (g_n >= 8 ? 768 : 0), 7 * 256, 3 * 256);\n    vox_look(60, 0 - 120, 40, 0);\n", &f3);
  ok(f1 && f2 && f3, "vox_see skip: the test cart was made from view.ember");
  if (!(f1 && f2 && f3)) return;
  // one run with the skip, one without it: the same pictures, tick by tick; the world changes at tick 5 and the camera at tick 8
  struct Run { std::vector<std::vector<uint8_t>> pics; long long draws = 0, skips = 0, u1f = 0, u1fv = 0, aim_up = 0; bool ok_ = true; };
  auto run = [&](bool skip_on) {
    Run r;
    ShaderGl& sg = sgm;
    sg.clear_programs();
    sg.set_see_skip(skip_on);
    const long long d0 = sg.see_draws(), s0 = sg.see_skips(), a0 = sg.aim_uploads();
    ec_shade_host(1);
    if (!load_src(t, 0)) { r.ok_ = false; return r; }
    std::vector<int> prog_of;
    g_n_u1f = g_n_u1fv = 0;
    for (int tick = 0; tick < 12; ++tick) {
      ec_tick(0);
      Compared c;
      if (!draw_gpu(sg, prog_of, c, err, nullptr)) { r.ok_ = false; break; }
      r.pics.push_back(c.gpu_idx);
      if (std::getenv("SHADER_GL_VERBOSE")) std::printf("  skip run (%s): tick %d draws %lld skips %lld shades %d sky %d c1 %d c2 %d cam %d\n", skip_on ? "on" : "off", tick, sg.see_draws(), sg.see_skips(), c.shades, count_of(c.gpu_idx, 0), count_of(c.gpu_idx, 1), count_of(c.gpu_idx, 2), ec_shade_info(0, 5));
    }
    r.draws = sg.see_draws() - d0; r.skips = sg.see_skips() - s0; r.aim_up = sg.aim_uploads() - a0; r.u1f = g_n_u1f; r.u1fv = g_n_u1fv;
    ec_shade_host(0);
    sg.set_see_skip(true);
    return r;
  };
  const Run on = run(true), off = run(false);
  ok(on.ok_ && off.ok_ && on.pics.size() == 12 && off.pics.size() == 12, "vox_see skip: both runs drew 12 pictures (" + err + ")");
  if (!(on.ok_ && off.ok_)) return;
  bool same = true;
  for (size_t i = 0; i < 12; ++i) same = same && compare_pics(on.pics[i], off.pics[i]).total == 0;
  std::printf("VOX_SEE_SKIP with the skip: %lld passes drawn, %lld left out; without: %lld drawn, %lld left out; Uniform1f %lld, Uniform1fv %lld per run\n",
              on.draws, on.skips, off.draws, off.skips, on.u1f, on.u1fv);
  ok(same, "vox_see skip: every picture is the same with the pass left out and drawn again");
  bool moved = false;
  for (size_t i = 1; i < 12; ++i) { const int d = compare_pics(on.pics[i - 1], on.pics[i]).total; moved = moved || d > 0; if (std::getenv("SHADER_GL_VERBOSE")) std::printf("  skip run: tick %zu differs from the one before in %d px (size %zu)\n", i, d, on.pics[i].size()); }
  ok(moved, "vox_see skip control: the world's change and the camera's change are seen in the pictures");
  ok(off.skips == 0 && off.draws == 12, "vox_see skip control: switched off, every picture draws the pass");
  ok(on.skips >= 5 && on.draws >= 3 && on.draws <= 7, "vox_see skip: a still world and camera leave the pass out, a change draws it (drawn " + std::to_string(on.draws) + ", left out " + std::to_string(on.skips) + ")");
  ok(off.aim_up <= 1, "vox_see: the aim table (all 0 while the aim is off) is sent once, not with every picture (" + std::to_string(off.aim_up) + " in " + std::to_string(off.draws) + " passes)");
  // the walk handed over before the picture (see_ahead): the same pictures and not one pass more; the first picture has no programs yet and is drawn as ever
  g_ahead = true; g_ahead_n = 0;
  const Run ahead = run(true);
  g_ahead = false;
  bool same_a = ahead.ok_ && ahead.pics.size() == 12;
  for (size_t i = 0; same_a && i < 12; ++i) same_a = compare_pics(on.pics[i], ahead.pics[i]).total == 0;
  std::printf("VOX_SEE_AHEAD handed over in %d of 12 pictures, %lld passes drawn (without: %lld)\n", g_ahead_n, ahead.draws, on.draws);
  ok(same_a && g_ahead_n == 11 && ahead.draws == on.draws, "vox_see ahead: a walk handed over before its picture is drawn once and gives the same picture");
  ok(on.u1fv > 0 && on.u1f < 24, "vox_see skip: the 24 camera numbers go in one call (Uniform1f " + std::to_string(on.u1f) + " for " + std::to_string(on.draws) + " passes)");
}


// Cairnlight itself (the real shader, the real world after a few ticks): vox_see against the walk, chip and processor
void cairnlight_see_test(ShaderGl& sg) {
  std::string src;
  for (int i = 0; i < ec_catalog_count(); ++i)
    if (std::string(ec_catalog_name_ptr(i), size_t(ec_catalog_name_len(i))) == "cairnlight") src.assign(ec_catalog_src_ptr(i), size_t(ec_catalog_src_len(i)));
  if (src.empty()) { std::printf("SHADER_GL cairnlight: not in this build's catalog, skipped\n"); return; }
  std::string err;
  bool found = false;
  // Whichever of the two the cart has (it is chosen by measurements on the handheld), the test makes the other from a copy: the walk pass is proven on
  // the real shader and the real world either way.
  const std::string see_line = "let h: Hit = vox_behind(x, y, gl_reach);", walk_line = "let h: Hit = walk(vox, vox_pos(), vox_ray(x, y), gl_reach);";   // (the cart looks through glass with vox_behind; the walk has no panes: the test compares the pass with the shader's own walk where there is no glass)
  const bool has_see = src.find(see_line) != std::string::npos;
  const std::string see_src = has_see ? src : repl(src, walk_line, see_line, &found);
  const std::string walk_src = has_see ? repl(src, see_line, walk_line, &found) : src;
  ok(found, "cairnlight vox_see: the cart's walk or vox_see line is there to be changed");
  if (!found) return;
  const int ticks = 90;
  const std::vector<uint8_t> A = picture(sg, 1, see_src, ticks, err), B = picture(sg, 1, walk_src, ticks, err), C = picture(sg, 0, see_src, ticks, err);
  int sky = 0;
  for (uint8_t v : A) sky += v == 0;
  ok(A.size() == 23040 && B.size() == 23040 && C.size() == 23040, "cairnlight vox_see: the pictures were made (" + err + ")");
  const Diff ab = compare_pics(B, A), ac = compare_pics(C, A);
  std::printf("CAIRNLIGHT_SEE chip with vox_see vs chip with walk: %d px differ; chip vs processor: %d px differ (%d colours of 16 used)\n", ab.total, ac.total, [&] { int n = 0; for (int c = 0; c < 16; ++c) n += count_of(A, c) > 0; return n; }());
  ok(ab.total == 0, "cairnlight vox_see: the same picture as the walk, to the pixel");
  ok(ac.total * 1000 <= 23040 * 5, "cairnlight vox_see: the chip's picture is the processor's (<= 0.5%)");
}


// Glass and ice (plan_LONG_LAND 5.7): the chip's second pass with the bend against the processor's twin (`seek`), the colour of every pixel says the whole hit and how many panes the ray went through.
// 60 views of tests/shaders_vox/glass_view.ember (8 chosen, 52 from a seeded place and turn, a third of them close to a pane), each at most 40 pixels apart. Controls: the pass left out (the glass is a cube
// with holes again) must change the picture, a glass that does not bend (index 1.0 for both) must change it, and ice made a plain cube must change it.
void glass_tests(ShaderGl& sg, const std::string& repo, const std::string& outdir) {
  std::string err, src;
  if (!read_file(repo + "/console/tests/shaders_vox/glass_view.ember", src)) { ok(false, "glass: read the fixture"); return; }
  const std::string cam0 = "vox_cam(8 * 256 + 97, 5 * 256 + 83, 2 * 256 + 61);\n    vox_look(0, 0 - 20, 40, 0);";
  if (src.find(cam0) == std::string::npos) { ok(false, "glass: the fixture's camera line is there"); return; }
  struct View { const char* name; int x, y, z, yaw, pitch; };
  const View views[] = {
    {"wall from the front", 8 * 256 + 97, 5 * 256 + 83, 2 * 256 + 61, 0, -20}, {"wall from the side", 1 * 256 + 41, 6 * 256 + 83, 9 * 256 + 77, 1024, -60},
    {"wall at a slant", 2 * 256 + 41, 5 * 256 + 63, 4 * 256 + 77, 400, -40}, {"window from outside", 23 * 256 + 97, 5 * 256 + 83, 12 * 256 + 61, 0, -10},
    {"window close", 22 * 256 + 197, 5 * 256 + 150, 14 * 256 + 41, 40, -10}, {"ice", 22 * 256 + 140, 5 * 256 + 140, 1 * 256 + 101, 0, 0},
    {"ice from the side", 18 * 256 + 41, 6 * 256 + 41, 5 * 256 + 203, 3072 + 100, -90}, {"tower", 9 * 256 + 41, 6 * 256 + 83, 20 * 256 + 61, 3072, -5},
  };
  uint32_t r = 0x6A55E5u;
  auto rnd = [&](int n) { r = r * 1664525u + 1013904223u; return int((r >> 8) % uint32_t(n)); };
  int bad = 0, worst = 0, glass_px = 0; std::string worst_cam; std::vector<uint8_t> first_chip;
  for (int i = 0; i < 60; ++i) {
    View v;
    if (i < 8) v = views[i];
    else {
      v.name = "place";
      v.x = 256 + 1 + 2 * rnd(30 * 256 - 1); v.y = 4 * 256 + 3 + 2 * rnd(5 * 128); v.z = 256 + 1 + 2 * rnd(30 * 256 - 1);
      if (i % 3 == 0) { static const int near_pane[][3] = {{8, 5, 5}, {8, 5, 12}, {23, 5, 13}, {23, 5, 14}, {22, 5, 3}, {10, 5, 7}, {6, 5, 18}, {6, 5, 22}}; const int* c = near_pane[rnd(8)]; v.x = c[0] * 256 + rnd(255); v.y = c[1] * 256 + rnd(255); v.z = c[2] * 256 + rnd(255); }
      v.yaw = rnd(4096); v.pitch = rnd(500) - 350;
    }
    const std::string cam = "vox_cam(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + ");\n    vox_look(" + std::to_string(v.yaw) + ", " + std::to_string(v.pitch) + ", 40, 0);";
    const std::string s1 = repl(src, cam0, cam);
    const std::vector<uint8_t> B = picture(sg, 0, s1, 3, err), C = picture(sg, 1, s1, 3, err);
    if (B.size() != 23040 || C.size() != 23040) { ok(false, "glass: the pictures of view " + std::to_string(i) + " were made (" + err + ")"); return; }
    const Diff bc = compare_pics(B, C);
    if (i == 0) { first_chip = C; write_ppm(outdir, "glass.wall.chip", C); write_ppm(outdir, "glass.wall.cpu", B); }
    if (i == 3) { write_ppm(outdir, "glass.window.chip", C); write_ppm(outdir, "glass.window.cpu", B); }
    if (i == 5) { write_ppm(outdir, "glass.ice.chip", C); write_ppm(outdir, "glass.ice.cpu", B); }
    glass_px += ec_vox_clear() != 0;
    if (bc.total > worst) { worst = bc.total; worst_cam = cam; }
    if (bc.total > 40) { ++bad; if (bad <= 8) std::printf("GLASS_VIEW %d (%s): chip vs processor %d px (%d inside a face): %s\n", i, v.name, bc.total, bc.interior, cam.c_str()); }
  }
  std::printf("GLASS_VIEWS 60 views, the second pass with clear blocks drawn in %d of them: worst %d px, %d over 40\n", glass_px, worst, bad);
  ok(glass_px >= 40, "glass: clear blocks were in view in most of the views (" + std::to_string(glass_px) + ")");
  ok(bad == 0, "glass: the chip matches the processor (<= 40 px) in 60 views, worst " + std::to_string(worst) + " px at " + worst_cam);
  // the frame holds at every distance: the wall of glass from 12, 22 and (in a longer world) 40 blocks, straight and at a slant. The chip matches the processor, and the frame is in the picture: the same
  // view of a glass without a frame (its picture's border not counted: no holes flag) is another picture. Before the frame followed the rule of built things (e_vox_built) it was gone from about nine blocks on.
  {
    const std::string big = repl(src, "vox_new(32, 24, 32);", "vox_new(32, 24, 64);");
    struct Far { const char* name; int z, yaw, least; bool big; } fars[] = {{"12 blocks", 20 * 256 + 77, 2048, 500, false}, {"22 blocks", 30 * 256 + 101, 2048, 250, false}, {"22 blocks at a slant", 30 * 256 + 101, 2048 + 150, 200, false}, {"40 blocks", 48 * 256 + 53, 2048, 60, true}};
    for (const Far& fv : fars) {
      const std::string cam = "vox_cam(8 * 256 + 97, 6 * 256 + 83, " + std::to_string(fv.z) + ");\n    vox_look(" + std::to_string(fv.yaw) + ", 0 - 10, 40, 0);";
      const std::string s1 = repl(fv.big ? big : src, cam0, cam), s0 = repl(s1, "vox_block(2, 1, 1, 4 + 33 * 256);", "vox_block(2, 1, 1, 33 * 256);");
      const std::vector<uint8_t> B = picture(sg, 0, s1, 3, err), C = picture(sg, 1, s1, 3, err), N = picture(sg, 1, s0, 3, err);
      if (B.size() != 23040 || C.size() != 23040 || N.size() != 23040) { ok(false, std::string("glass frame: the pictures from ") + fv.name + " were made (" + err + ")"); break; }
      const int bc = compare_pics(B, C).total, fr = compare_pics(C, N).total;
      if (&fv == &fars[1]) { write_ppm(outdir, "glass.far.chip", C); write_ppm(outdir, "glass.far.noframe", N); }
      std::printf("GLASS_FRAME_VIEW from %s: chip vs processor %d px; the frame is %d px of the picture\n", fv.name, bc, fr);
      ok(bc <= 40, std::string("glass frame from ") + fv.name + ": the chip matches the processor (" + std::to_string(bc) + " px)");
      ok(fr >= fv.least, std::string("glass frame from ") + fv.name + ": the frame is in the picture (" + std::to_string(fr) + " px differ from a glass without one, at least " + std::to_string(fv.least) + ")");
    }
  }
  // no second pass without glass in view: looking away from every clear block draws none (a world with glass elsewhere costs the pass nothing)
  {
    const std::string big = repl(src, "vox_new(32, 24, 32);", "vox_new(96, 24, 96);");   // (the glass stands in the first 40 blocks; the eye is far off in the corner)
    picture(sg, 1, repl(big, cam0, "vox_cam(80 * 256 + 97, 5 * 256 + 83, 80 * 256 + 61);\n    vox_look(0, 0 - 20, 40, 0);"), 3, err);
    const int c_away = ec_vox_clear(), b_away = ec_vox_boxes();
    picture(sg, 1, repl(big, cam0, "vox_cam(80 * 256 + 97, 5 * 256 + 83, 80 * 256 + 61);\n    vox_look(2549, 0 - 20, 40, 0);"), 3, err);
    const int c_front = ec_vox_clear();
    std::printf("GLASS_VIEW_TEST looking away from the glass: second pass %d (clear %d); looking at it: clear %d\n", b_away, c_away, c_front);
    ok(c_away == 0 && b_away == 0 && c_front == 1, "glass: no second pass while no clear block is in view, one while there is (away " + std::to_string(c_away) + "/" + std::to_string(b_away) + ", front " + std::to_string(c_front) + ")");
  }
  // controls
  {
    const std::string s1 = repl(src, cam0, "vox_cam(" + std::to_string(views[3].x) + ", " + std::to_string(views[3].y) + ", " + std::to_string(views[3].z) + ");\n    vox_look(0, 0 - 10, 40, 0);");
    const std::vector<uint8_t> A = picture(sg, 1, s1, 3, err);
    g_no_clear = true; const std::vector<uint8_t> N = picture(sg, 1, s1, 3, err); g_no_clear = false;
    std::printf("GLASS_CONTROL the pass left out: %d px differ\n", compare_pics(A, N).total);
    ok(compare_pics(A, N).total > 23040 / 50, "glass control: with the second pass left out (glass a cube with holes) the picture is another (" + std::to_string(compare_pics(A, N).total) + " px)");
    const std::string s5 = repl(src, cam0, "vox_cam(" + std::to_string(views[5].x) + ", " + std::to_string(views[5].y) + ", " + std::to_string(views[5].z) + ");\n    vox_look(0, 0, 40, 0);");
    const std::vector<uint8_t> I = picture(sg, 1, s5, 3, err);
    const std::vector<uint8_t> P = picture(sg, 1, repl(s5, "vox_block(3, 2, 2, 34 * 256);", "vox_block(3, 2, 2, 2);"), 3, err);   // ice as a plain block
    ok(compare_pics(I, P).total > 23040 / 100, "glass control: ice made a plain cube is seen by the comparison (" + std::to_string(compare_pics(I, P).total) + " px)");
  }
}

// Cairnlight at its three view distances (64, 128 and 160 blocks), the chip against the processor, at places that are hard for a walk: the open meadow, a lookout over the
// whole island, a lake at dusk, a night with 48 lamps, a cave, a field of dense reeds, under water (looking out, up, at a slope, down at the bed, under a raft, at dusk and at night: the program `sea`), the far teeth. The cart is the bundled one with a small driver that starts the
// world by itself and stands the player at a place (the way tools/make_cairnlight_bench_carts.cjs does), drawn by the shaders on the processor (gl_force) and by the chip.
struct ClScene { const char* name; int world; double x, z; double y; double dy; double yaw, pitch; int time; bool lamps; bool reeds; bool raft = false; bool mlamps = false; bool flamps = false; bool fshade = false; bool flat_far = false; bool village = false; bool glass = false; int river = 0; };
void cairnlight_views_test(ShaderGl& sg) {
  std::string src;
  for (int i = 0; i < ec_catalog_count(); ++i)
    if (std::string(ec_catalog_name_ptr(i), size_t(ec_catalog_name_len(i))) == "cairnlight") src.assign(ec_catalog_src_ptr(i), size_t(ec_catalog_src_len(i)));
  if (src.empty()) { std::printf("SHADER_GL cairnlight views: not in this build's catalog, skipped\n"); return; }
  const ClScene scenes[] = {
    {"meadow_day", 1, 60.5, 68.5, -1, 0, 0, 4, 9000, false, false},
    {"lookout_day", 1, 89.5, 62.5, 30, 0, 200, -4, 9000, false, false},
    {"lake_dusk", 1, 75.5, 76.5, -1, 0, 75, -3, 26500, false, false},
    {"night_lamps", 1, 60.5, 68.5, -1, 0, 0, 4, 31000, true, false},
    {"cave", 0, 106.5, 84.5, 17, 0, 90, 0, 9000, false, false},
    {"dense_reeds", 1, 60.5, 68.5, -1, 0, 0, 2, 9000, false, true},
    {"under_water", 1, 92.5, 78.5, -1, -2, 180, 5, 9000, false, false},
    {"under_up", 1, 92.5, 78.5, -1, -2, 180, 35, 9000, false, false},   // the surface seen from below
    {"under_slope", 1, 86.5, 78.5, -1, -2, 270, -12, 9000, false, false},   // the sea bed rising to the shore (the walk under water stops at the ground)
    {"under_bed", 1, 92.5, 78.5, -1, -2, 180, -38, 9000, false, false},      // the net of light on the bed
    {"under_raft", 1, 92.5, 78.5, -1, -2, 180, 35, 9000, false, false, true},   // a raft of blocks above: a gap in the beams
    {"under_dusk", 1, 92.5, 78.5, -1, -2, 180, 30, 26500, false, false},
    {"under_night", 1, 92.5, 78.5, -1, -2, 180, 30, 31000, false, false},
    {"teeth_far", 1, 62.5, 128.5, -1, 0, 0, 6, 9000, false, false},
    {"far_lamps", 3, 60.5, 68.5, -1, 0, 0, 3, 31000, false, false, false, false, true},   // lamps 30 to 38 blocks round the eye with the near view cut to 24 blocks: they are sparks of the far map's fourth byte
    {"far_shade_east", 3, 60.5, 68.5, -1, 30, 90, -20, 24000, false, false, false, false, false, true},   // dusk: walls of slate 10 high, 30 blocks east and west, seen from 16 blocks up with the near view cut to 24: the land behind them is in their shade
    {"far_shade_west", 3, 60.5, 68.5, -1, 30, 270, -20, 24000, false, false, false, false, false, true},
    {"moving_lamps", 3, 60.5, 68.5, -1, 0, 0, 4, 31000, false, false, false, true},   // eight lamps that move (lamp_moving), at night
    {"moving_lamps_dusk", 3, 75.5, 76.5, -1, 0, 75, -3, 26500, false, false, false, true},
    {"village_day", 3, 60.5, 68.5, -1, 0, 0, -20, 9000, false, false, false, false, false, false, false, true},   // the village of the first march from its north side
    {"village_night", 3, 60.5, 68.5, -1, 0, 0, -20, 31000, false, false, false, false, false, false, false, true},
    {"glass_day", 1, 60.5, 68.5, -1, 0, 0, 2, 9000, false, false, false, false, false, false, false, false, true},   // a ring of panes and ice three blocks round the eye, lamps behind it
    {"glass_night", 3, 60.5, 68.5, -1, 0, 20, 2, 31000, false, false, false, false, false, false, false, false, true},
    {"river_day", 3, 60.5, 68.5, -1, 0, 40, -28, 9000, false, false, false, false, false, false, false, false, false, 1},          // the first river south of home, which drifts along its bed, with rings on it
    {"river_sleet", 3, 60.5, 68.5, -1, 0, 40, -28, 9000, false, false, false, false, false, false, false, false, false, 2},        // ... and sleet, and the wake of a boat
    {"river_night", 3, 60.5, 68.5, -1, 0, 40, -28, 31000, false, false, false, false, false, false, false, false, false, 2},
  };
  const char* only = std::getenv("CL_VIEW_ONLY");
  const int views[3] = {64, 128, 160};
  auto text_for = [&](const ClScene& sc, int vi, bool* good) {
    bool f1 = false, f2 = false, f3 = false;
    std::string t = repl(src, "global g_set_view: i64 = 1;", "global g_set_view: i64 = " + std::to_string(vi) + ";", &f1);
    t = repl(t, "global gl_force: i64 = 0;", "global gl_force: i64 = 1;", &f2);
    t = repl(t, "@on_tick\nfn tick() {", "fn cl_inner_bench() {", &f3);
    const std::string gw = "global g_world: i64 = ";          // the scene's own world from the first tick, whatever world a first start shows
    const size_t at = t.find(gw);
    if (at != std::string::npos) t[at + gw.size()] = char('0' + sc.world);
    if (sc.flat_far) t = repl(t, "seen = h.land == 1 ? far_seen(h.farx) : vox_sunlit(h);", "seen = h.land == 1 ? 1.0 : vox_sunlit(h);", &f1);   // (the control: far land is always in the sun)
    bool f4 = true;
    if (sc.river == 2) t = repl(t, "gl_bw = bt_on ? bt_sp as f32 * 0.00014 : 0.0;", "gl_bw = 0.9;", &f4);
    if (sc.river == 3) t = repl(t, "let t = frame(); let bx = (ex >> 11) - 8;", "if (g_world > 0) { return; } let t = frame(); let bx = (ex >> 11) - 8;", &f4);   // (the control: nothing lives on the water)
    *good = f1 && f2 && f3 && f4 && at != std::string::npos;
    std::string d = "\nglobal bv_t: i64 = 0;\nglobal bv_play: i64 = 0;\nglobal bv_x: i64 = 0;\nglobal bv_y: i64 = 0;\nglobal bv_z: i64 = 0;\n";
    if (sc.lamps) d += "fn bv_lamps() {\n for (let mut k: i64 = 0; k < 48; k += 1) {\n  let a: i64 = (k * 4096) / 48;\n  let r: i64 = 7 + (k % 3) * 4;\n  let x: i64 = 60 + (isin(a) * r) / 16384;\n  let z: i64 = 66 + (icos(a) * r) / 16384;\n  vox_set(x, top_cell(x, z, 46) + 1, z, B_LAMP);\n }\n}\n";
    if (sc.raft) d += "fn bv_raft() {\n let y: i64 = top_cell(92, 78, 46) + 1;\n for (let mut x: i64 = 84; x < 101; x += 1) { for (let mut z: i64 = 70; z < 87; z += 1) { vox_set(x, y, z, 9); } }\n}\n";
    if (sc.flamps) d += "fn bv_fl() {\n for (let mut k: i64 = 0; k < 96; k += 1) {\n  let a: i64 = (k * 4096) / 96;\n  let r: i64 = 30 + (k % 3) * 4;\n  let x: i64 = 60 + (isin(a) * r) / 16384;\n  let z: i64 = 68 + (icos(a) * r) / 16384;\n  vox_set(x, top_cell(x, z, 46) + 1, z, B_LAMP);\n }\n}\n";
    if (sc.fshade) d += "fn bv_fsh() {\n for (let mut z: i64 = 30; z < 110; z += 1) {\n  for (let mut s: i64 = 0; s < 2; s += 1) {\n   let x: i64 = s == 0 ? 30 : 90;\n   let t: i64 = top_cell(x, z, 63) + 1;\n   for (let mut y: i64 = t; y < t + 10 && y < 62; y += 1) { vox_set(x, y, z, B_SLATE); }\n  }\n }\n}\n";
    if (sc.mlamps) d += "fn bv_ml() {\n for (let mut k: i64 = 0; k < 8; k += 1) {\n  let a: i64 = k * 512 + bv_t * 6;\n  let r: i64 = (3 + k % 2) * 256;\n  lamp_moving(g_px + (isin(a) * r) / 16384, g_py + 128 + k * 40, g_pz + (icos(a) * r) / 16384, 9, 8 + k);\n }\n}\n";
    if (sc.glass) d += "fn bv_glass() {\n let y: i64 = top_cell(60, 68, 46) + 1;\n for (let mut a: i64 = 0 - 3; a <= 3; a += 1) { for (let mut h: i64 = 0; h < 4; h += 1) {\n  let b: i64 = (a & 1) == 0 ? B_GLASS : B_ICE;\n  vox_set(60 + a, y + h, 65, b); vox_set(60 + a, y + h, 71, b); vox_set(57, y + h, 68 + a, b); vox_set(63, y + h, 68 + a, b);\n } }\n vox_set(58, y, 62, B_LAMP); vox_set(62, y + 1, 74, B_LAMP);\n}\n";
    if (sc.reeds) d += "fn bv_plants(c: i64) {\n let x: i64 = 46 + c;\n for (let mut z: i64 = 56; z < 86; z += 1) {\n  let h: i64 = ((x * 73 + z * 151 + (x ^ z) * 31 + x * z) & 1023) % 100;\n  let y: i64 = top_cell(x, z, 46) + 1;\n  if (h < 50 && vox_get(x, y, z) == 0 && vox_get(x, y - 1, z) != B_WATER) { vox_set(x, y, z, B_REEDS); }\n }\n}\n";
    d += "@on_tick\nfn tick() {\n bv_t += 1;\n if (g_mode == M_TITLE && bv_t > 30) {\n  if (g_world != " + std::to_string(sc.world) + ") { g_world = " + std::to_string(sc.world) + "; g_new = 0; g_mode = M_LOAD; g_gen = 0; g_lt = 0; g_mt = 0; g_music = 0 - 1; g_have_save = 0; return; }\n  start_play(); bv_play = 0;\n }\n " + std::string(sc.mlamps ? "if (g_mode == M_PLAY) { bv_ml(); }\n " : "") + "cl_inner_bench();\n if (g_mode == M_PLAY) {\n  bv_play += 1;\n  g_time = " + std::to_string(sc.time) + " + g_t0;\n";
    if (sc.lamps) d += "  if (bv_play == 2) { bv_lamps(); }\n";
    if (sc.flamps) d += "  if (bv_play == 60) { bv_fl(); }\n";
    if (sc.fshade) d += "  if (bv_play == 60) { bv_fsh(); }\n";
    if (sc.raft) d += "  if (bv_play == 2) { bv_raft(); }\n";
    if (sc.glass) d += "  if (bv_play == 60) { bv_glass(); }\n";
    if (sc.village) d += "  if (bv_play == 2) { fi_sync(); let mut m: i64 = 0; while (m < 16 && !village_at(m & 3, m >> 2)) { m += 1; } bv_x = g_vp_x; bv_y = g_vp_y; bv_z = g_vp_z; }\n";   // (the game asks village_at for other marches later)
    if (sc.river) d += "  if (bv_play == 2) { bv_x = march_x(0, 0) + 14; bv_z = march_z(0, 0) + 30; while (bv_z < 400 && ll_ground(bv_x, bv_z) > LL_SEA - 2) { bv_z += 1; } }\n" + std::string(sc.river == 1 ? "" : "  g_sleet = 1;\n") + "  if (bv_play % 50 == 0) { ring((bv_x + 2) * 256, (bv_z + 4) * 256, 220); ring((bv_x - 1) * 256, (bv_z + 6) * 256, 90); }\n";
    if (sc.reeds) d += "  if (bv_play >= 3 && bv_play < 33) { bv_plants(bv_play - 3); }\n";
    const int px = int(std::floor(sc.x)), pz = int(std::floor(sc.z));
    d += "  g_vy = 0; g_lag = 0; g_ground = 0;\n  g_px = " + std::to_string(int(sc.x * 256)) + "; g_pz = " + std::to_string(int(sc.z * 256)) + ";\n  g_py = " + (sc.y >= 0 ? std::to_string(int(sc.y * 256)) : "(top_cell(" + std::to_string(px) + ", " + std::to_string(pz) + ", 46) + 1 + (" + std::to_string(int(sc.dy)) + ")) * 256") + ";\n";
    if (sc.village) d += "  if (bv_play >= 2) { let t: i64 = top_cell(bv_x, bv_z - 24, 62); g_px = bv_x * 256 + 128; g_py = ((t > bv_y ? t : bv_y) + 10) * 256; g_pz = (bv_z - 24) * 256 + 128; if (bv_play < 5) { player_place(); } }\n";
    if (sc.river) d += "  if (bv_play >= 2) { g_px = bv_x * 256 + 128; g_py = (LL_SEA + 3) * 256; g_pz = bv_z * 256 + 128; if (bv_play < 5) { player_place(); } }\n";
    d += "  g_yaw16 = " + std::to_string(int(std::lround(sc.yaw * 4096 / 360)) * 16) + "; g_pitch16 = " + std::to_string(int(std::lround(sc.pitch * 1000 / 88)) * 16) + ";\n }\n}\n";
    return t + d;
  };
  const int ticks = 720;
  std::vector<uint8_t> light[2];   // of the last picture of the processor and of the chip
  auto one = [&](const ClScene& sc, int vi, int how, std::string& err) {
    std::vector<uint8_t> out;
    bool good = false;
    const std::string t = text_for(sc, vi, &good);
    if (!good) { err = "the cart's lines to change were not found"; return out; }
    ec_shade_host(0);
    if (!load_src(t, 0)) { err = "load"; return out; }
    ec_far_set(0, sc.flamps || sc.fshade ? 24 : 96);   // (the far lamps: the near view ends at 24 blocks, so that the lamps 30 blocks off are cells of the far map)
    for (int k = 0; k < ticks - 1; ++k) ec_tick(0);
    if (how == 1) ec_shade_host(1);
    ec_tick(0);
    light[how].clear();
    if (how == 0) { out.assign(ec_framebuffer(), ec_framebuffer() + 23040); if (ec_light_plane()) light[0].assign(ec_light_plane(), ec_light_plane() + 23040); }
    else {
      std::vector<int> prog_of;
      Compared r;
      if (draw_gpu(sg, prog_of, r, err, nullptr)) { out = r.gpu_idx; light[1] = r.gpu_lvl; }
      if (sc.flamps || sc.fshade || std::getenv("CL_FAR_EQ")) {   // (the chip's far texture is the core's)
        std::vector<uint8_t> cf; int n = 0, first = -1;
        if (sg.read_far(cf) && cf.size() == size_t(vox::kFarBytes)) for (size_t i = 0; i < cf.size(); ++i) if (cf[i] != vox::far_data()[i]) { ++n; if (first < 0) first = int(i); }
        int lit = 0, mapped = 0; for (size_t i = 0; i < size_t(256) * 256; ++i) { mapped += vox::far_data()[i * 4] != 0; lit += vox::far_data()[i * 4 + 3] >= 128; }
        ok(n == 0, std::string("cairnlight view ") + sc.name + ": the chip's far map is the core's after this and the scenes before (" + std::to_string(n) + " bytes differ)");
        std::printf("CL_FAR_EQ %s: %d bytes differ (first %d); %d cells with a height, %d with a lamp byte\n", sc.name, n, first, mapped, lit);
      }
    }
    ec_shade_host(0);
    return out;
  };
  sg.clear_programs();
  std::vector<std::pair<std::string, std::vector<uint8_t>>> unders;   // the pictures under water at the default view: they must differ from each other
  for (const ClScene& sc : scenes) {
    if (only && std::string(only).find(sc.name) == std::string::npos) continue;
    std::vector<uint8_t> cpu_by[3], chip_by[3];
    for (int vi = 0; vi < 3; ++vi) {
      std::string err;
      const std::vector<uint8_t> cpu = one(sc, vi, 0, err), chip = one(sc, vi, 1, err);
      cpu_by[vi] = cpu; chip_by[vi] = chip;
      ok(cpu.size() == 23040 && chip.size() == 23040, std::string("cairnlight view ") + sc.name + " " + std::to_string(views[vi]) + ": the pictures were made (" + err + ")");
      if (cpu.size() != 23040 || chip.size() != 23040) continue;
      if (const char* to = std::getenv("CL_VIEW_OUT"))   // for comparing two builds, or two texts (EMBER_GLSL_TEXT): the pictures: a byte of colour a pixel, then a byte of light
        for (int how = 0; how < 2; ++how) if (std::FILE* f = std::fopen((std::string(to) + "/" + sc.name + "_" + std::to_string(views[vi]) + (how ? ".chip" : ".cpu")).c_str(), "wb")) { const auto& q = how ? chip : cpu; std::fwrite(q.data(), 1, q.size(), f); std::fwrite(light[how].data(), 1, light[how].size(), f); std::fclose(f); }
      const Diff d = compare_pics(cpu, chip);
      int colours = 0;
      for (int c = 0; c < 16; ++c) colours += count_of(cpu, c) > 0;
      std::printf("CAIRNLIGHT_VIEW %-12s view %3d: chip vs processor %d px differ (%d at an edge-free place), %d colours of 16\n", sc.name, views[vi], d.total, d.interior, colours);
      ok(colours >= 4, std::string("cairnlight view ") + sc.name + " " + std::to_string(views[vi]) + ": the picture is a world, not a loading screen");
      ok(d.total * 1000 <= 23040 * 5, std::string("cairnlight view ") + sc.name + " " + std::to_string(views[vi]) + ": the chip's picture is the processor's (<= 0.5%)");
      if (sc.flamps && vi == 2) {   // the control: the same view without the lamps far away is another picture (sparks on the horizon)
        ClScene off = sc; off.flamps = false;
        const std::vector<uint8_t> cpu0 = one(off, vi, 0, err), chip0 = one(off, vi, 1, err);
        const int a = cpu0.size() == 23040 ? compare_pics(cpu0, cpu).total : 0, b = chip0.size() == 23040 ? compare_pics(chip0, chip).total : 0;
        std::printf("CAIRNLIGHT_VIEW %-12s the far lamps change %d px on the processor, %d on the chip\n", sc.name, a, b);
        ok(a > 100 && b > 100, std::string("cairnlight view ") + sc.name + ": the lamps of the far map are seen (" + std::to_string(a) + " and " + std::to_string(b) + " px)");
      }
      if (sc.river) {   // rings and waves are light more than colour: both are compared. The control: the same view with nothing living on the water is another picture
        const std::vector<uint8_t> l0 = light[0], l1 = light[1];
        auto other = [](const std::vector<uint8_t>& c0, const std::vector<uint8_t>& m0, const std::vector<uint8_t>& c1, const std::vector<uint8_t>& m1) {
          if (c0.size() != 23040 || c1.size() != 23040 || m0.size() != 23040 || m1.size() != 23040) return 23040;
          int n = 0; for (size_t i = 0; i < 23040; ++i) n += c0[i] != c1[i] || m0[i] != m1[i]; return n; };
        const int same = other(cpu, l0, chip, l1);
        std::printf("CAIRNLIGHT_VIEW %-12s view %3d: %d px differ in colour or light\n", sc.name, views[vi], same);
        ok(same * 1000 <= 23040 * 5, std::string("cairnlight view ") + sc.name + " " + std::to_string(views[vi]) + ": the water's light is the processor's, too (" + std::to_string(same) + " px)");
        if (vi == 2) {
          ClScene off = sc; off.river = 3;
          const std::vector<uint8_t> cpu0 = one(off, vi, 0, err), m0 = light[0], chip0 = one(off, vi, 1, err);
          const int a = cpu0.size() == 23040 ? other(cpu0, m0, cpu, l0) : 0, b = chip0.size() == 23040 ? other(chip0, light[1], chip, l1) : 0;
          std::printf("CAIRNLIGHT_VIEW %-12s drift, rings, sleet and wake change %d px on the processor, %d on the chip\n", sc.name, a, b);
          ok(a > 1000 && b > 1000, std::string("cairnlight view ") + sc.name + ": the life on the water is seen (a control: the comparison above can fail; " + std::to_string(a) + " and " + std::to_string(b) + " px)");
        }
      }
      if (sc.fshade && vi == 2) {   // the control: the same view with the far land always in the sun is another picture
        ClScene off = sc; off.flat_far = true;
        const std::vector<uint8_t> cpu0 = one(off, vi, 0, err), chip0 = one(off, vi, 1, err);
        const int a = cpu0.size() == 23040 ? compare_pics(cpu0, cpu).total : 0, b = chip0.size() == 23040 ? compare_pics(chip0, chip).total : 0;
        std::printf("CAIRNLIGHT_VIEW %-12s the far shade changes %d px on the processor, %d on the chip\n", sc.name, a, b);
        ok(a >= 5 && b >= 5, std::string("cairnlight view ") + sc.name + ": the far land is in shade behind the walls (a control: the far land always in the sun is another picture; " + std::to_string(a) + " and " + std::to_string(b) + " px)");
      }
      if (sc.mlamps && vi == 2) {   // the control: the same view without the eight lamps is another picture (the lamps are seen, by the chip as by the processor)
        ClScene off = sc; off.mlamps = false;
        const std::vector<uint8_t> cpu0 = one(off, vi, 0, err), chip0 = one(off, vi, 1, err);
        const int a = cpu0.size() == 23040 ? compare_pics(cpu0, cpu).total : 0, b = chip0.size() == 23040 ? compare_pics(chip0, chip).total : 0;
        std::printf("CAIRNLIGHT_VIEW %-12s eight lamps change %d px on the processor, %d on the chip\n", sc.name, a, b);
        ok(a > 100 && b > 100, std::string("cairnlight view ") + sc.name + ": the eight lamps that move are seen (a control: the comparison above can fail; " + std::to_string(a) + " and " + std::to_string(b) + " px)");
      }
    }
    if (std::string(sc.name).compare(0, 6, "under_") == 0 && cpu_by[1].size() == 23040) unders.emplace_back(sc.name, cpu_by[1]);
    // the control: the setting is seen. Where the land reaches beyond 40 blocks, the picture at 160 is not the one at 64, on the chip and on the processor, and the chip at 160 is
    // not the processor at 64 (so a chip that ignored the setting would fail the comparison above)
    if (cpu_by[0].size() == 23040 && cpu_by[2].size() == 23040 && chip_by[2].size() == 23040 && sc.world == 1 && !sc.reeds && sc.dy == 0 && !sc.lamps && !sc.glass) {
      const int a = compare_pics(cpu_by[0], cpu_by[2]).total, b = compare_pics(chip_by[0], chip_by[2]).total, c = compare_pics(cpu_by[0], chip_by[2]).total;
      std::printf("CAIRNLIGHT_VIEW %-12s the view setting changes %d px on the processor, %d on the chip; the chip at 160 against the processor at 64: %d\n", sc.name, a, b, c);
      ok(a > 20 && b > 20 && c > 20, std::string("cairnlight view ") + sc.name + ": 160 blocks show more than 64 (a control: the comparison above can fail)");
    }
  }
  // each scene under water is its own picture (a scene that was not under water, or one the driver did not place, would repeat another)
  for (size_t i = 0; i < unders.size(); ++i)
    for (size_t j = i + 1; j < unders.size(); ++j) {
      const int d = compare_pics(unders[i].second, unders[j].second).total;
      ok(d > 300, "cairnlight under water: " + unders[i].first + " and " + unders[j].first + " are different pictures (" + std::to_string(d) + " px)");
    }
}


// --glsl-dump: the text of every bundled cart's shaders (the catalog) and of the example and test shaders, as "GLSL name k fnv64 length", for comparing two builds
// (a change to the writer must not change the text of a shader that does not use the new thing; plan_GPU_SHADERS 10, the three rules).
int glsl_dump(const std::string& repo) {
  auto fnv = [](const char* p, int n) { uint64_t h = 1469598103934665603ull; for (int i = 0; i < n; ++i) { h ^= (uint8_t)p[i]; h *= 1099511628211ull; } return h; };
  auto one = [&](const std::string& name, const std::string& src) {
    char* buf = ec_src_buffer(int(src.size()));
    std::memcpy(buf, src.data(), src.size());
    if (ec_load(int(src.size()), 1) < 0) { std::printf("GLSL %s LOAD-FAILED\n", name.c_str()); return; }
    for (int k = 0; k < ec_shader_count(); ++k)
    {
      std::printf("GLSL %s %d %016llx %d\n", name.c_str(), k, (unsigned long long)fnv(ec_shader_glsl(k), ec_shader_glsl_len(k)), ec_shader_glsl_len(k));
      if (const char* dd = std::getenv("GLSL_DUMP_DIR")) {   // the texts themselves, for a diff
        std::string fn = std::string(dd) + "/" + name + "." + std::to_string(k) + ".frag";
        for (char& ch : fn) if (ch == '/' && &ch > &fn[std::string(dd).size()]) ch = '_';
        if (std::FILE* f = std::fopen(fn.c_str(), "wb")) { std::fwrite(ec_shader_glsl(k), 1, size_t(ec_shader_glsl_len(k)), f); std::fclose(f); }
      }
    }
  };
  ec_set_backend(0);
  for (int i = 0; i < ec_catalog_count(); ++i)
    one(std::string(ec_catalog_name_ptr(i), size_t(ec_catalog_name_len(i))), std::string(ec_catalog_src_ptr(i), size_t(ec_catalog_src_len(i))));
  for (const char* d : {"/console/tests/shaders/", "/console/examples/shaders/", "/console/examples/shaders/lagoon/", "/console/tests/shaders_vox/"}) {
    std::vector<std::string> names;
    if (DIR* dd = opendir((repo + d).c_str())) { while (dirent* e = readdir(dd)) { std::string n = e->d_name; if (n.size() > 6 && n.substr(n.size() - 6) == ".ember") names.push_back(n); } closedir(dd); }
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) { std::string src; if (read_file(repo + d + n, src)) one(std::string(d + 1) + n, src); }
  }
  return 0;
}


// ------------------------------------------------------------------------------------------------------------------------------
// Endless worlds on the chip (plan step 7): the same cart as shader_endless_test draws on the processor; the chip has to draw the same picture (<= 0.5%, none inside a face)
std::string g_ecart;
struct EPose { int64_t dx = 0, dz = 0, px = 40, pz = 40, yaw = 0, pitch = -200, walk = 0, stop = 0; bool see = false; };
std::string ecart_for(const EPose& p) {
  std::string t = g_ecart;
  auto r = [&](const std::string& a, const std::string& b) { bool f = false; t = repl(t, a, b, &f); if (!f) { std::fprintf(stderr, "endless cart: no '%s'\n", a.c_str()); std::exit(2); } };
  r("const DX: i64 = 0;", "const DX: i64 = " + std::to_string(p.dx) + ";");
  r("const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(p.dz) + ";");
  r("const PX: i64 = 40 * 256;", "const PX: i64 = " + std::to_string(p.px * 256 + 64) + ";");
  r("const PZ: i64 = 40 * 256;", "const PZ: i64 = " + std::to_string(p.pz * 256 + 192) + ";");
  r("const YAW: i64 = 0;", "const YAW: i64 = " + std::to_string(p.yaw) + ";");
  r("const PITCH: i64 = -200;", "const PITCH: i64 = " + std::to_string(p.pitch) + ";");
  if (p.walk) r("@on_tick\nfn tick() {\n    cls(0);\n    vox_cam(PX + DX * 256, PY, PZ + DZ * 256);",
                "global g_t: i64 = 0;\n\n@on_tick\nfn tick() {\n    cls(0);\n    if (g_t < " + std::to_string(p.stop ? p.stop : 1000000) + ") { g_t += 1; }\n    vox_cam(PX + DX * 256 + g_t * " + std::to_string(p.walk) + ", PY, PZ + DZ * 256);");
  if (p.see) r("walk(vox, eye, d, REACH)", "vox_see(x, y, REACH)");
  return t;
}
int plan_exec(ShaderGl& sg, int budget) {   // what a host does with a plan; the number of ops
  if (!ec_vox_info(0)) return 0;
  ec_vox_rects(g_vox_rects);
  const int nops = ec_vox_plan(budget);
  std::vector<ShaderGl::VoxOp> ops(static_cast<size_t>(nops));
  for (int i = 0; i < nops; ++i) ops[size_t(i)] = {ec_vox_op(i, 0), ec_vox_op(i, 1), ec_vox_op(i, 2), ec_vox_op(i, 3)};
  ShaderGl::VoxFrame vf;
  vf.ops = ops.data(); vf.n_ops = nops; vf.cells = ec_vox_cells(); vf.heights = ec_vox_heights(); vf.display = ec_vox_info(7);
  vf.look = ec_vox_look(); vf.look_ver = ec_vox_info(6); vf.look_h = ec_vox_info(12);
  for (int d = 0; d < 3; ++d) vf.dims[d] = ec_vox_info(1 + d);
  vf.dims[3] = ec_vox_info(4);
  far_fill(sg, vf);
  sg.vox_frame(vf);
  return nops;
}
// An endless copy as the chip holds it against the window: every column's 64 cells (and its 64 of light) where e_vox_tx puts them, and the map of heights
bool endless_copy_equals(ShaderGl& sg, int copy) {
  std::vector<uint8_t> gpu, map;
  const uint8_t* cells = ec_vox_cells();
  if (copy < 0 || !cells || !sg.read_vox_copy(copy, gpu) || (gpu.size() != size_t(2048) * 2048 && gpu.size() != size_t(4096) * 2048)) return false;
  const int planes = int(gpu.size() / (size_t(2048) * 2048));
  for (int px = 0; px < 256; ++px)
    for (int pz = 0; pz < 256; ++pz) {
      const size_t tx = size_t(pz & 31) << 6, ty = size_t(((px & 240) << 3) | ((pz >> 5) << 4) | (px & 15));
      for (int pl = 0; pl < planes; ++pl) {
        const uint8_t* a = &gpu[(ty + size_t(pl) * 2048) * 2048 + tx];
        const uint8_t* b = cells + size_t(pl) * 4194304 + (size_t(px) * 256 + size_t(pz)) * 64;
        if (std::memcmp(a, b, 64) == 0) continue;
        if (pl != 0 || planes < 2 || !g_vox_rects) return false;
        for (int y = 0; y < 64; ++y) if ((b[y] & 0x80) ? !(a[y] & 0x80) : a[y] != b[y]) return false;   // (where the light has a plane of its own the cells' plane is sent for blocks only: an air cell's light is not asked of it)
      }
    }
  if (!sg.read_vox_map(copy, map) || !ec_vox_heights()) return false;
  return map.size() == 256u * 576u * 4u && std::memcmp(map.data(), ec_vox_heights(), map.size()) == 0;
}
struct EPic { std::vector<uint8_t> idx, lvl; int ready = 0, ticks = 0, copy_equal = -1; bool good = false; };
// the cart loaded and ticked until the land round the eye is all made (and, on the chip, all up and the plan empty), then drawn: how 0 the processor, 1 the chip
EPic epicture(ShaderGl& sg, int how, const std::string& cart, int budget, std::string& err, bool reset = true, double* compile_ms = nullptr) {
  EPic r;
  sg.clear_programs();
  ec_shade_host(how);
  g_vox_budget = budget;
  if (reset) ec_vox_gpu_reset();
  if (!load_src(cart)) { err = "load"; ec_shade_host(0); return r; }
  int64_t u = 0;
  int quiet = 0, last = -1;
  for (int t = 0; t < (ec_far_info(0) || t < 3 ? 6000 : 1500) && quiet < 6; ++t, ++r.ticks) {
    ec_tick(0);
    const int n = how ? plan_exec(sg, budget) : 0;
    const int rd = int(vox::ready_radius(&u));
    const bool copy = !how || (ec_vox_info(7) >= 0 && ec_vox_info(8) == 1 && n == 0);
    const bool farok = !ec_far_info(0) || (ec_far_info(3) >= 126 && ec_far_info(2) >= 126);   // (a far map: filled out to its edge, exact)
    quiet = ((rd >= 112 || !vox::state().endless) && rd == last && copy && farok) ? quiet + 1 : 0;
    last = rd;
  }
  r.ready = last;
  ec_tick(0);
  if (!how) { r.idx.assign(ec_framebuffer(), ec_framebuffer() + 23040); const uint8_t* lp = ec_light_plane(); r.lvl.assign(lp ? lp : ec_framebuffer(), (lp ? lp : ec_framebuffer()) + 23040); }
  else {
    std::vector<int> prog_of;
    Compared c;
    if (!draw_gpu(sg, prog_of, c, err, compile_ms)) { ec_shade_host(0); return r; }
    r.idx = c.gpu_idx; r.lvl = c.gpu_lvl;
    r.copy_equal = endless_copy_equals(sg, ec_vox_info(7)) ? 1 : 0;
  }
  ec_shade_host(0);
  r.good = (r.ready >= 112 || !vox::state().endless) && r.idx.size() == 23040;
  return r;
}
int distinct_colours(const std::vector<uint8_t>& a) { bool seen[256] = {}; int n = 0; for (uint8_t v : a) if (!seen[v]) { seen[v] = true; ++n; } return n; }
// the picture's light, too: a level is 0..100 (255 ambient); a pixel's level may differ by 2 (float rounding), no more than 0.5% of the pixels may
bool lvl_matches(const EPic& chip, const EPic& cpu, int* big = nullptr) {
  int n = 0;
  if (chip.lvl.size() != 23040 || cpu.lvl.size() != 23040) { if (big) *big = 23040; return false; }
  for (size_t i = 0; i < 23040; ++i) n += std::abs(int(chip.lvl[i]) - int(cpu.lvl[i])) > 2;
  if (big) *big = n;
  return n * 1000 <= 23040 * 5;
}
bool chip_matches(const std::vector<uint8_t>& chip, const std::vector<uint8_t>& cpu, Diff* out = nullptr) {
  const Diff d = compare_pics(chip, cpu);
  if (out) *out = d;
  return chip.size() == 23040 && cpu.size() == 23040 && d.interior == 0 && d.total * 1000 <= 23040 * 5;
}

bool pic_matches(const EPic& g, const EPic& c, Diff* out = nullptr, int* lbig = nullptr) { const bool a = chip_matches(g.idx, c.idx, out); const bool b = lvl_matches(g, c, lbig); return a && b; }


// the control of the chip's coarse start: the walk starts 1.5 blocks too far (every ray that the table frees starts inside what it is meant to find)
const char* aimed_too_far(int kind) {
  static std::string t[3];
  if (t[kind].empty()) {
    t[kind] = ec_see_glsl_aimed(kind);
    const std::string a = "e_vt0 = s * 0.999 * sqrt(1.0 + a.x * a.x + a.y * a.y)";
    const size_t i = t[kind].find(a);
    if (i != std::string::npos) t[kind].replace(i, a.size(), "e_vt0 = (s + 1.5) * 0.999 * sqrt(1.0 + a.x * a.x + a.y * a.y)");
    else { std::fprintf(stderr, "coarse start control: the start line was not found\n"); std::exit(2); }
  }
  return t[kind].c_str();
}
// the walk text of the coarse start must exist for all three worlds (an empty text means a piece was not found and the host falls back to the plain walk)
// the coarse start between the sections: off, as the tests were written; AIM_ALL=1 (for development) leaves it on in every section, as the console has it by default
void aim_rest(ShaderGl& sg) { if (std::getenv("AIM_ALL")) sg.set_chip_aim(&ec_aim_glsl, &ec_see_glsl_aimed); else sg.set_chip_aim(nullptr, nullptr); }
bool aim_texts_exist() { for (int k = 0; k < 3; ++k) if (!*ec_aim_glsl(k) || !*ec_see_glsl_aimed(k)) return false; return true; }

// The far map (console/tests/shaders_vox/far_view.ember): the chip draws the processor's picture near and far from home, in every direction over the map's own seam
void far_gpu_tests(ShaderGl& sg, const std::string& repo) {
  std::string err, base;
  if (!read_file(repo + "/console/tests/shaders_vox/far_view.ember", base)) { ok(false, "read far_view.ember"); return; }
  std::printf("== the far map on the chip ==\n");
  auto cart_for = [&](int64_t dx, int64_t dz, int64_t px, int64_t pz, int64_t yaw, int64_t pitch, int mark) {
    std::string t = base;
    auto r = [&](const std::string& a, const std::string& b) { bool f = false; t = repl(t, a, b, &f); if (!f) { std::fprintf(stderr, "far cart: no '%s'\n", a.c_str()); std::exit(2); } };
    r("const DX: i64 = 0;", "const DX: i64 = " + std::to_string(dx) + ";");
    r("const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(dz) + ";");
    r("const PX: i64 = 40 * 256;", "const PX: i64 = " + std::to_string(px * 256 + 64) + ";");
    r("const PZ: i64 = 40 * 256;", "const PZ: i64 = " + std::to_string(pz * 256 + 192) + ";");
    r("const YAW: i64 = 0;", "const YAW: i64 = " + std::to_string(yaw) + ";");
    r("const PITCH: i64 = -60;", "const PITCH: i64 = " + std::to_string(pitch) + ";");
    if (mark) r("const MARK: i64 = 0;", "const MARK: i64 = 1;");
    return t;
  };
  int bad = 0, n = 0, farpx_min = 1 << 30;
  const int64_t P[][4] = {{0, 0, 40, 40}, {100000000, -50000000, 40, 40}, {-3000000, -77777760, 40, 40}, {256 * 3, 256 * 2, 3, 3}, {1024 * 5 - 3, 1024 * 3 - 3, 3, 3}, {256 * 1020, 256 * 1019, 5, 9}};
  for (const auto& d : P)
    for (int64_t yaw = 0; yaw < 4096; yaw += 512) {
      const std::string cart = cart_for(d[0], d[1], d[2], d[3], yaw, -60, 0);
      const EPic g = epicture(sg, 1, cart, 1 << 30, err), c = epicture(sg, 0, cart, 1 << 30, err);
      Diff df; int lb = 0;
      const bool m = g.good && c.good && chip_matches(g.idx, c.idx, &df) && (lvl_matches(g, c, &lb) || lb * 100 <= 23040);   // (the light of a far pixel on the horizon may differ in up to 1% of the picture: rays 480 blocks long meet an edge differently by one rounding)
      if (!m && g.good && c.good) { int rows[144] = {}; for (size_t i = 0; i < 23040; ++i) if (g.idx[i] != c.idx[i] || std::abs(int(g.lvl[i]) - int(c.lvl[i])) > 2) ++rows[i / 160]; std::printf("  differing pixels by row:"); for (int y = 0; y < 144; ++y) if (rows[y]) std::printf(" %d:%d", y, rows[y]); std::printf("\n"); }
      ++n; if (!m) { ++bad; std::printf("  far place (%lld, %lld) yaw %lld: %d px differ (%d inside a face), light %d; %s\n", (long long)d[0], (long long)d[1], (long long)yaw, df.total, df.interior, lb, err.c_str()); }
      std::vector<uint8_t> chipfar;
      if (yaw == 0) {   // the far map as the chip holds it is the core's, byte for byte (the rows that changed went up, none was missed)
        const EPic gg = epicture(sg, 1, cart, 1 << 30, err);
        const bool eq = sg.read_far(chipfar) && chipfar.size() == size_t(vox::kFarBytes) && std::memcmp(chipfar.data(), vox::far_data(), chipfar.size()) == 0;
        ++n; if (!eq || !gg.good) { ++bad; std::printf("  far place (%lld, %lld): the chip's far map is not the core's\n", (long long)d[0], (long long)d[1]); }
      }
      const EPic gm = epicture(sg, 1, cart_for(d[0], d[1], d[2], d[3], yaw, -60, 1), 1 << 30, err);
      int farpx = 0; for (uint8_t v : gm.idx) farpx += v == 14;
      farpx_min = std::min(farpx_min, farpx);
    }
  std::printf("FAR_SIZE walk pass of an endless world %zu bytes of GLSL, with the far map %zu bytes\n", std::strlen(ec_see_glsl_endless()), std::strlen(ec_see_glsl_far()));
  std::printf("FAR_GPU %d pictures, %d differ from the processor (fewest far pixels in a picture: %d)\n", n, bad, farpx_min);
  ok(n > 0 && bad == 0, "far chip: the chip draws the processor's picture with the far map near and far from home, in 8 directions each, over the map's own seam");
  ok(farpx_min > 200, "far chip: every one of those pictures has far pixels (the far map is what is drawn)");
  // the chip's coarse start (a pass of 20 x 18 that frees the first blocks of every square of rays): 40 views with it equal the walk from the eye (<= 0.5% of the pixels, none inside a
  // face) and the processor's picture; the start 1.5 blocks too far must be seen to be wrong
  ok(aim_texts_exist(), "coarse start: the pass and the walk that starts there have a text for a bounded, an endless and a far world");
  {
    int views = 0, bad = 0, worst = 0; long aimed_draws = 0;
    std::vector<std::string> carts;
    for (const auto& d : P)
      for (int64_t yaw = 0; yaw < 4096; yaw += 512) carts.push_back(cart_for(d[0], d[1], d[2], d[3], yaw, -60, 0));
    std::vector<EPic> plain;
    for (int i = 0; i < 40; ++i) plain.push_back(epicture(sg, 1, carts[size_t(i)], 1 << 30, err));
    sg.set_chip_aim(&ec_aim_glsl, &ec_see_glsl_aimed);
    for (int i = 0; i < 40; ++i) {
      const EPic a = epicture(sg, 1, carts[size_t(i)], 1 << 30, err);
      Diff df; const bool m = a.good && plain[size_t(i)].good && chip_matches(a.idx, plain[size_t(i)].idx, &df);
      ++views; if (!m) { ++bad; std::printf("  coarse start view %d: %d px differ from the walk from the eye (%d inside a face)\n", i, df.total, df.interior); }
      worst = std::max(worst, df.total); aimed_draws = sg.see_draws();
    }
    std::printf("AIM_CHIP %d views with the coarse start, %d differ from the walk from the eye, most differing pixels %d of 23040\n", views, bad, worst);
    ok(views == 40 && bad == 0, "coarse start: 40 views of the far world are the walk from the eye's (<= 0.5%, none inside a face)");
    // control: the start 1.5 blocks too far
    sg.set_chip_aim(&ec_aim_glsl, &aimed_too_far);
    int caught = 0;
    for (int i = 0; i < 40; i += 3) {
      const EPic a = epicture(sg, 1, carts[size_t(i)], 1 << 30, err);
      if (a.good && plain[size_t(i)].good && !chip_matches(a.idx, plain[size_t(i)].idx)) ++caught;
    }
    aim_rest(sg);
    std::printf("AIM_CHIP_CONTROL start 1.5 blocks too far caught in %d of 14 views\n", caught);
    ok(caught >= 3, "coarse start control: a start 1.5 blocks too far is seen to be wrong (" + std::to_string(caught) + " of 14 views)");
    (void)aimed_draws;
  }
  // controls: the map read one cell off, and the wrap left out (the chip's text edited; the processor's picture is the true one)
  const std::pair<std::string, std::string> edits[2] = {
    {"texelFetch(u_far, ivec2(w & 255, u & 255), 0)", "texelFetch(u_far, ivec2(w & 255, (u + 1) & 255), 0)"},
    {"texelFetch(u_far, ivec2(w & 255, u & 255), 0)", "texelFetch(u_far, ivec2(w & 255, clamp(u - (((u_ve[0] + ((u_ve[7] >> 16) & 3) * 256 + 1024 + u_ve[5]) >> 2) & -256), 0, 255)), 0)"}};
  for (int k = 0; k < 2; ++k) {
    int caught = 0, tried = 0;
    for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3072)}) {
      const std::string cart = cart_for(1024 * 5 - 3, 1024 * 3 - 3, 3, 3, yaw, -60, 0);
      edit_glsl(edits[k]);
      const EPic g = epicture(sg, 1, cart, 1 << 30, err);
      edit_glsl({});
      const EPic c = epicture(sg, 0, cart, 1 << 30, err);
      ++tried;
      if (g.good && c.good && !pic_matches(g, c)) ++caught;
    }
    std::printf("FAR_GPU_CONTROL %s caught %d of %d\n", k == 0 ? "map one cell off" : "wrap left out", caught, tried);
    ok(caught >= 1, std::string("far chip control: ") + (k == 0 ? "with the map read one cell off" : "with the wrap left out") + " the picture is seen to be wrong (" + std::to_string(caught) + " of " + std::to_string(tried) + ")");
  }
}

// Shapes made of boxes in endless worlds (plan_BLOCK_SHAPES 9, step 2): the endless fixtures with a scatter of slabs, stairs, panels, a leaf and a post over every piece's border. The chip's second pass
// (a text for an endless world, and for one with the far map: after a miss the walk goes on over the far map) draws the processor's picture, 40 views of each; with the second pass left out
// the chip shows cubes and is seen to be wrong.
// glass: a third of the scattered blocks are glass, a third ice (two high, so a look goes through a wall of them) and the rest the shapes (the chip's second pass bends the looks and draws the shapes behind the glass)
void shapes_endless_tests(ShaderGl& sg, const std::string& repo, bool glass) {
  std::printf(glass ? "== glass and ice in endless worlds on the chip ==\n" : "== shapes in endless worlds on the chip ==\n");
  struct Kind { const char* name; const char* file; const char* anchor; const char* pitch; const char* cut; };
  const Kind kinds[2] = {{"endless", "endless_view.ember", "if ((lx & 63) == 11 && (lz & 63) < 40 && h > 21)", "const PITCH: i64 = -200;", "const PITCH: i64 = -90;"},
                         {"far", "far_view.ember", "if (tower(lx, lz)) { vox_box(at(x, h, z), at(x, 59, z), TOWER, -1); }", "const PITCH: i64 = -60;", "const PITCH: i64 = -60;"}};
  const int64_t P[][4] = {{0, 0, 40, 40}, {100000000, -50000000, 40, 40}, {-3000000, -77777760, 40, 40}, {256 * 3, 256 * 2, 3, 3}, {1024 * 5 - 3, 1024 * 3 - 3, 3, 3}, {256 * 1020, 256 * 1019, 5, 9}};
  for (int ki = 0; ki < 2; ++ki) {
    const Kind& K = kinds[ki];
    std::string base;
    if (!read_file(repo + "/console/tests/shaders_vox/" + K.file, base)) { ok(false, std::string("read ") + K.file); continue; }
    auto r = [&](const std::string& a, const std::string& b) { bool f = false; base = repl(base, a, b, &f); if (!f) { std::fprintf(stderr, "shapes cart: no '%s'\n", a.c_str()); std::exit(2); } };
    // the scatter: a shape on about one column in 6 of the dry land (it stands across every border of a piece of 16 and of the window), twelve kinds
    const size_t at = base.find(K.anchor);
    if (at == std::string::npos) { ok(false, std::string("shapes cart: the anchor of ") + K.name); continue; }
    const size_t eol = base.find('\n', at);
    base.insert(eol + 1, "            if (h > 22 && h < 34 && hash(lx + 17, lz) % 6 == 0) { vox_set(x, h, z, 8 + hash(lz, lx + 5) % 12); }\n");
    std::string blocks;
    const int shape[12] = {4, 5, 8, 9, 10, 11, 12, 13, 14, 15, 16, 20};
    for (int k = 0; k < 12; ++k) blocks += "    vox_block(" + std::to_string(8 + k) + ", 3, 3, " + (glass && k % 3 == 0 ? std::string("33 * 256") : (glass && k % 3 == 1 ? std::string("34 * 256") : "2 + " + std::to_string(shape[k]) + " * 256")) + ");\n";
    r("    vox_endless(1);", blocks + "    vox_endless(1);");
    if (glass) r("{ vox_set(x, h, z, 8 + hash(lz, lx + 5) % 12); }", "{ vox_set(x, h, z, 8 + hash(lz, lx + 5) % 12); vox_set(x, h + 1, z, 8 + hash(lz, lx + 5) % 12); }");
    if (ki == 0) r("walk(vox, eye, d, REACH)", "vox_see(x, y, REACH)");   // (the fixture's own walk takes a shape as a cube; vox_see tests its boxes)
    int n = 0, bad = 0, worst = 0, boxed = 0, with_far = 0;
    for (const auto& d : P)
      for (int64_t yaw = 0; yaw < 4096; yaw += 512) {
        if (n >= 40) break;
        std::string t = base;
        auto rr = [&](const std::string& a, const std::string& b) { bool f = false; t = repl(t, a, b, &f); if (!f) { std::fprintf(stderr, "shapes cart: no '%s'\n", a.c_str()); std::exit(2); } };
        rr("const DX: i64 = 0;", "const DX: i64 = " + std::to_string(d[0]) + ";");
        rr("const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(d[1]) + ";");
        rr("const PX: i64 = 40 * 256;", "const PX: i64 = " + std::to_string(d[2] * 256 + 64) + ";");
        rr("const PZ: i64 = 40 * 256;", "const PZ: i64 = " + std::to_string(d[3] * 256 + 192) + ";");
        rr("const YAW: i64 = 0;", "const YAW: i64 = " + std::to_string(yaw) + ";");
        rr(K.pitch, K.cut);
        std::string err;
        const EPic g = epicture(sg, 1, t, 1 << 30, err);
        const int bx = ec_vox_boxes(); const long sd = static_cast<long>(sg.see_draws()); (void)sd;
        const EPic c = epicture(sg, 0, t, 1 << 30, err);
        Diff df; int lb = 0;
        const bool m = g.good && c.good && chip_matches(g.idx, c.idx, &df) && (lvl_matches(g, c, &lb) || lb * 100 <= 23040);
        ++n; boxed += bx != 0; with_far += ki == 1;
        worst = std::max(worst, df.total);
        if (!m || df.total > 40) { ++bad; std::printf("  shapes %s place (%lld, %lld) yaw %lld: %d px differ (%d inside a face), light %d, boxes in view %d; %s\n", K.name, (long long)d[0], (long long)d[1], (long long)yaw, df.total, df.interior, lb, bx, err.c_str()); }
      }
    std::printf("%s %s: %d views, %d of them with shapes or glass in view, %d beyond the borderline (at most 40 of 23,040 px differ), worst %d px\n", glass ? "GLASS_ENDLESS" : "SHAPES_ENDLESS", K.name, n, boxed, bad, worst);
    ok(n == 40 && bad == 0, std::string("shapes in an endless world (") + K.name + "): the chip's second pass draws the processor's picture in 40 views across the pieces' borders (<= 40 px each)");
    ok(boxed >= 30, std::string("shapes in an endless world (") + K.name + "): shapes are in view in most of the views (" + std::to_string(boxed) + " of 40)");
    // control: the second pass left out, the chip shows cubes
    int caught = 0, tried = 0;
    g_no_boxes = true;
    for (int i = 0; i < 12; ++i) {
      const auto& d = P[i % 6]; const int64_t yaw = (i / 6) * 1536;
      std::string t = base;
      auto rr = [&](const std::string& a, const std::string& b) { bool f = false; t = repl(t, a, b, &f); if (!f) std::exit(2); };
      rr("const DX: i64 = 0;", "const DX: i64 = " + std::to_string(d[0]) + ";");
      rr("const DZ: i64 = 0;", "const DZ: i64 = " + std::to_string(d[1]) + ";");
      rr("const PX: i64 = 40 * 256;", "const PX: i64 = " + std::to_string(d[2] * 256 + 64) + ";");
      rr("const PZ: i64 = 40 * 256;", "const PZ: i64 = " + std::to_string(d[3] * 256 + 192) + ";");
      rr("const YAW: i64 = 0;", "const YAW: i64 = " + std::to_string(yaw) + ";");
      rr(K.pitch, K.cut);
      std::string err;
      const EPic g = epicture(sg, 1, t, 1 << 30, err);
      g_no_boxes = false;
      const EPic c = epicture(sg, 0, t, 1 << 30, err);
      g_no_boxes = true;
      ++tried;
      Diff df;
      if (g.good && c.good && (!chip_matches(g.idx, c.idx, &df) || df.total > 40)) ++caught;
    }
    g_no_boxes = false;
    std::printf("SHAPES_ENDLESS_CONTROL %s: the second pass left out is seen to be wrong in %d of %d views\n", K.name, caught, tried);
    ok(caught >= 8, std::string("shapes in an endless world (") + K.name + ") control: with the second pass left out the chip shows cubes and is seen to be wrong (" + std::to_string(caught) + " of " + std::to_string(tried) + ")");
  }
  if (glass) return;
  // One cart, both worlds in one run (a game that goes from an island to an endless land): the second pass has a text for each kind of world, and the host must keep a program for each.
  // The cart starts in a bounded world with shapes in view (the bounded second pass is linked and drawn), then makes the endless world; the chip's picture there is the processor's.
  {
    std::string base;
    if (!read_file(repo + "/console/tests/shaders_vox/endless_view.ember", base)) { ok(false, "read endless_view.ember"); return; }
    auto r = [&](const std::string& a, const std::string& b) { bool f = false; base = repl(base, a, b, &f); if (!f) { std::fprintf(stderr, "both worlds cart: no '%s'\n", a.c_str()); std::exit(2); } };
    r("            if ((lx & 63) == 11 && (lz & 63) < 40 && h > 21) { vox_box(at(x, h, z), at(x, h + 3, z), STONE, -1); }",
      "            if ((lx & 63) == 11 && (lz & 63) < 40 && h > 21) { vox_box(at(x, h, z), at(x, h + 3, z), STONE, -1); }\n"
      "            if (h > 22 && h < 34 && hash(lx + 17, lz) % 6 == 0) { vox_set(x, h, z, 8 + hash(lz, lx + 5) % 12); }");
    std::string blocks;
    const int shape[12] = {4, 5, 8, 9, 10, 11, 12, 13, 14, 15, 16, 20};
    for (int k = 0; k < 12; ++k) blocks += "    vox_block(" + std::to_string(8 + k) + ", 3, 3, 2 + " + std::to_string(shape[k]) + " * 256);\n";
    r("    vox_endless(1);", blocks + "    vox_new(64, 40, 64);\n    vox_box(at(0, 0, 0), at(63, 20, 63), STONE, -1);\n"
      "    for (let mut i: i64 = 0; i < 400; i += 1) { vox_set(8 + (i * 7) % 48, 21, 8 + (i * 13) % 48, 8 + i % 12); }");
    r("const STONE: i64 = 1;", "global g_t: i64 = 0;\nconst STONE: i64 = 1;");
    r("    cls(0);", "    g_t = g_t + 1;\n    if (g_t == 4) { vox_endless(1); }\n    cls(0);");
    r("walk(vox, eye, d, REACH)", "vox_see(x, y, REACH)");
    r("const PITCH: i64 = -200;", "const PITCH: i64 = -90;");
    // how 1: the chip (one ShaderGl, its programs kept from the bounded picture to the endless one, as a console keeps them), how 0: the processor
    auto run = [&](int how, std::vector<uint8_t>& first, std::vector<uint8_t>& second, int& kinds, int& boxes) {
      std::string err; std::vector<int> prog_of; kinds = 0; boxes = 0;
      sg.clear_programs(); ec_shade_host(how); g_vox_budget = 1 << 30; ec_vox_gpu_reset();
      if (!load_src(base)) { ec_shade_host(0); return false; }
      bool good = true;
      for (int t = 0; t < 3; ++t) { ec_tick(0); if (how) plan_exec(sg, 1 << 30); }
      kinds |= 1 << ec_shader_info(ec_shade_info(0, 0), 9); boxes += ec_vox_boxes() != 0;
      if (how) { Compared c; good = draw_gpu(sg, prog_of, c, err, nullptr) && good; first = c.gpu_idx; } else first.assign(ec_framebuffer(), ec_framebuffer() + 23040);
      int64_t u = 0; int quiet = 0, last = -1;
      for (int t = 0; t < 1500 && quiet < 6; ++t) {
        ec_tick(0);
        const int n = how ? plan_exec(sg, 1 << 30) : 0;
        const int rd = int(vox::ready_radius(&u));
        const bool copy = !how || (ec_vox_info(7) >= 0 && ec_vox_info(8) == 1 && n == 0);
        quiet = (vox::state().endless && rd >= 112 && rd == last && copy) ? quiet + 1 : 0;
        last = rd;
      }
      ec_tick(0);
      kinds |= 1 << ec_shader_info(ec_shade_info(0, 0), 9); boxes += ec_vox_boxes() != 0;
      if (how) { Compared c; good = draw_gpu(sg, prog_of, c, err, nullptr) && good; second = c.gpu_idx; } else second.assign(ec_framebuffer(), ec_framebuffer() + 23040);
      ec_shade_host(0);
      if (!good) std::printf("  both worlds: %s\n", err.c_str());
      return good && last >= 112;
    };
    std::vector<uint8_t> g1, g2, c1, c2; int gk = 0, ck = 0, gb = 0, cb = 0;
    sg.set_chip_aim(&ec_aim_glsl, &ec_see_glsl_aimed);   // (with the coarse start, as the console has it by default)
    const bool gok = run(1, g1, g2, gk, gb);
    aim_rest(sg);
    const bool cok = run(0, c1, c2, ck, cb);
    Diff d1, d2;
    const bool m1 = gok && cok && chip_matches(g1, c1, &d1) && d1.total <= 40, m2 = gok && cok && chip_matches(g2, c2, &d2) && d2.total <= 40;
    std::printf("SHAPES_BOTH_WORLDS one run, bounded then endless: kinds seen %d (3: both), shapes in view in %d of 2 pictures; bounded %d px differ from the processor, endless %d px (%d inside a face)\n",
                gk, gb, d1.total, d2.total, d2.interior);
    ok(gk == 3 && gb == 2, "shapes in both worlds: the run draws a bounded world and then an endless one, shapes in view in both");
    ok(m1, "shapes in both worlds: the bounded picture is the processor's");
    ok(m2, "shapes in both worlds: after the bounded world the endless picture is the processor's (the second pass keeps a program for each kind of world)");
  }
}

// Pictures of the example for a person to look at (not a test): poses of the example's land and a run along the ground, as P6 files of 160 x 144 through the display's own light
// (lit.hpp: shown = colour * level / 100). `--far-pictures DIR [--far-near N] [--far-view N]`.
void write_ppm_shown(const std::string& path, const std::vector<uint8_t>& px, const std::vector<uint8_t>& lvl) {
  if (px.size() != 23040 || lvl.size() != 23040) return;
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  const uint8_t* pal = ec_palette_rgba();
  std::fprintf(f, "P6\n160 144\n255\n");
  for (size_t i = 0; i < px.size(); ++i) {
    const int r = lvl[i] > 100 ? 100 : lvl[i];
    for (int c = 0; c < 3; ++c) std::fputc((pal[(px[i] & 15) * 4 + size_t(c)] * r + 50) / 100, f);
  }
  std::fclose(f);
}
void far_pictures(ShaderGl& sg, const std::string& repo, const std::string& dir, int far_near, int view, int frames, int run_every) {
  std::string ex, err;
  if (!read_file(repo + "/console/examples/endless.ember", ex)) { std::fprintf(stderr, "no example\n"); return; }
  if (far_near > 0) ec_far_set(0, far_near);
  auto cart = [&](int64_t px, int64_t pz, int64_t yaw, bool walk) {
    std::string t = repl(ex, "global px: i64 = 100005200 * 256;", "global px: i64 = " + std::to_string(px * 256) + ";");
    t = repl(t, "global pz: i64 = (0 - 50002335) * 256;", "global pz: i64 = " + std::to_string(pz * 256) + ";");
    t = repl(t, "global yaw: i64 = 1500;", "global yaw: i64 = " + std::to_string(yaw) + ";");
    if (view > 0) t = repl(t, "global g_view: f32 = 480.0f;", "global g_view: f32 = " + std::to_string(view) + ".0f;");
    if (walk) { t = repl(t, "if (btn(0)) {", "if (frame() > 899) {"); t = repl(t, "btn(4) ? 180 : 60", "180"); }
    return t;
  };
  const int64_t X0 = 100005200, Z0 = -50002335;
  struct P { const char* name; int64_t dx, dz, yaw; };
  const P poses[] = {{"home0", 0, 0, 0}, {"home1", 0, 0, 1024}, {"home2", 0, 0, 2048}, {"home3", 0, 0, 3072}, {"a0", 900, -700, 0}, {"a1", 900, -700, 1024}, {"a2", 900, -700, 2048}, {"a3", 900, -700, 3072},
                     {"b0", -2600, 1300, 512}, {"b1", -2600, 1300, 1536}, {"b2", -2600, 1300, 2560}, {"b3", -2600, 1300, 3584}};
  std::vector<P> scan;
  std::vector<std::string> scan_names;
  if (std::getenv("FAR_SCAN")) {   // a grid of places and four directions each: to choose where the example starts
    for (int i = 0; i < 6; ++i) for (int y = 0; y < 4; ++y) { scan_names.push_back("scan" + std::to_string(i) + "_" + std::to_string(y)); scan.push_back({nullptr, 0, 0, 0}); }
    for (int i = 0; i < 6; ++i) for (int y = 0; y < 4; ++y) {
      P& q = scan[size_t(i * 4 + y)]; q.name = scan_names[size_t(i * 4 + y)].c_str();
      q.dx = int64_t(std::atoi(std::getenv("FAR_SCAN")) + 5000 * (i % 3) - 4000 * (i / 3)); q.dz = int64_t(1500 * (i / 3) + 700 * (i % 3) - 3000); q.yaw = y * 1024 + 256;
    }
  }
  if (std::getenv("FAR_POSES")) {   // "dx,dz,yaw;..." from home: any poses
    scan.clear(); scan_names.clear();
    std::string v = std::getenv("FAR_POSES");
    std::vector<std::array<long long, 3>> L;
    for (size_t at = 0; at < v.size();) {
      long long a = 0, b = 0, c = 0; int used = 0;
      if (std::sscanf(v.c_str() + at, "%lld,%lld,%lld%n", &a, &b, &c, &used) < 3) break;
      L.push_back({a, b, c}); at += size_t(used); if (at < v.size() && v[at] == ';') ++at;
    }
    for (size_t i = 0; i < L.size(); ++i) scan_names.push_back("p" + std::to_string(i));
    for (size_t i = 0; i < L.size(); ++i) scan.push_back({scan_names[i].c_str(), int64_t(L[i][0]), int64_t(L[i][1]), int64_t(L[i][2])});
  }
  if (std::getenv("FAR_YAWS")) { scan.clear(); scan_names.clear(); for (int i = 0; i < 16; ++i) scan_names.push_back("yaw" + std::to_string(i)); for (int i = 0; i < 16; ++i) scan.push_back({scan_names[size_t(i)].c_str(), 0, 0, int64_t(std::atoi(std::getenv("FAR_YAWS")) + (std::getenv("FAR_YSTEP") ? std::atoi(std::getenv("FAR_YSTEP")) : 30) * i)}); }
  for (const P& p : scan.empty() ? std::vector<P>(poses, poses + 12) : scan) {
    const EPic g = epicture(sg, 1, cart(X0 + p.dx, Z0 + p.dz, p.yaw, false), 1 << 30, err);
    std::printf("far picture %s: %s, ready %d, far ok %d\n", p.name, g.good ? "ok" : "NOT ready", g.ready, ec_far_info(2));
    write_ppm_shown(dir + "/pic_" + p.name + ".ppm", g.idx, g.lvl);
    if (std::getenv("FAR_MAP")) {   // the far map from above (north is up, east right): colour by block, shade by height; the eye is the middle
      const uint8_t* D = vox::far_data();
      const int64_t ex = (X0 + p.dx) >> 2, ez = (Z0 + p.dz) >> 2;   // the eye's cell (the cart stands there)
      { std::FILE* fb = std::fopen((dir + "/map_" + p.name + ".bin").c_str(), "wb");   // raw: 256 x 256 cells (x, then z) of (1 + height, block), then the eye's cell (x, z) as two int64
        if (fb) { std::fwrite(D, 1, size_t(256) * 256 * 4, fb); const int64_t e2[2] = {ex, ez}; std::fwrite(e2, sizeof e2, 1, fb); std::fclose(fb); } }
      std::FILE* f = std::fopen((dir + "/map_" + p.name + ".ppm").c_str(), "wb");
      if (f) {
        std::fprintf(f, "P6\n256 256\n255\n");
        for (int row = 0; row < 256; ++row) for (int col = 0; col < 256; ++col) {
          const int cx = int((ex - 128 + col) & 255), cz = int((ez - 128 + row) & 255);
          const int h = D[(size_t(cx) * 256 + size_t(cz)) * 4] - 1, id = D[(size_t(cx) * 256 + size_t(cz)) * 4 + 1];
          int r = 128, gg = 128, b = 128;
          switch (id) { case 4: r = 40; gg = 90; b = 170; break; case 5: r = 220; gg = 200; b = 140; break; case 3: r = 60; gg = 150; b = 110; break; case 6: r = 245; gg = 245; b = 250; break;
                        case 1: r = 140; gg = 130; b = 120; break; case 7: r = 20; gg = 80; b = 90; break; case 11: r = 255; gg = 40; b = 40; break; default: break; }
          const int sh = id == 4 ? 100 : 55 + h * 2;
          std::fputc(std::min(255, r * sh / 100), f); std::fputc(std::min(255, gg * sh / 100), f); std::fputc(std::min(255, b * sh / 100), f);
        }
        std::fclose(f);
      }
    }
    if (std::getenv("FAR_TOWERS")) {   // where the towers of the far map are, in blocks from the eye (east, south)
      const uint8_t* D = vox::far_data();
      int64_t cx_eye = 0, cz_eye = 0; { int64_t hx, hz; vox::window_home(&hx, &hz); cx_eye = (hx + ec_vox_info(9 - 9) * 0) >> 2; cz_eye = hz >> 2; }
      std::printf("  towers from home:");
      for (int sx = 0; sx < 256; ++sx) for (int sz = 0; sz < 256; ++sz) if (D[(size_t(sx) * 256 + size_t(sz)) * 4 + 1] == 11 && D[(size_t(sx) * 256 + size_t(sz)) * 4] > 40) {
        int64_t ex = ((int64_t(sx) - (cx_eye & 255) + 128) & 255) - 128, ez = ((int64_t(sz) - (cz_eye & 255) + 128) & 255) - 128;
        std::printf(" (%lld,%lld)", (long long)ex * 4, (long long)ez * 4);
      }
      std::printf("\n");
    }
  }
  if (std::getenv("FAR_WALKYAWS")) {   // which directions a run from the start is free to go: the picture after 120 ticks against the first
    std::string ys = std::getenv("FAR_WALKYAWS");
    for (size_t at = 0; at < ys.size();) {
      const int yw = std::atoi(ys.c_str() + at);
      at = ys.find(',', at); at = at == std::string::npos ? ys.size() : at + 1;
      ec_shade_host(1); g_vox_budget = 1 << 20; ec_vox_gpu_reset(); sg.clear_programs();
      if (!load_src(cart(X0, Z0, yw, true))) return;
      std::vector<int> pof; std::vector<uint8_t> first, last; int moved = 0;
      for (int t = 0; t < 1400; ++t) {
        ec_tick(0); plan_exec(sg, g_vox_budget);
        if (t == 1319 || t == 1399) { Compared c; if (!draw_gpu(sg, pof, c, err, nullptr)) return; (t == 1319 ? first : last) = c.gpu_idx; }
      }
      for (size_t i = 0; i < first.size(); ++i) moved += first[i] != last[i];
      std::printf("walk yaw %d: %d pixels differ between ticks 420 and 500 of the run\n", yw, moved);
    }
    ec_shade_host(0);
    return;
  }
  if (frames > 0) {   // a run: the cart's tick walks forward at a run; a picture every `run_every` ticks
    ec_shade_host(1);
    g_vox_budget = 1 << 20;
    ec_vox_gpu_reset();
    sg.clear_programs();
    if (!load_src(cart(X0, Z0, 2600, true))) { std::fprintf(stderr, "load failed\n"); return; }
    std::vector<int> prog_of;
    int shot = 0;
    for (int t = 0; t < frames * run_every + 900; ++t) {
      ec_tick(0);
      plan_exec(sg, g_vox_budget);
      if (t >= 900 && (t - 900) % run_every == 0) {
        Compared c;
        if (!draw_gpu(sg, prog_of, c, err, nullptr)) { std::fprintf(stderr, "draw: %s\n", err.c_str()); break; }
        char nm[64]; std::snprintf(nm, sizeof nm, "/walk_%04d.ppm", shot++);
        write_ppm_shown(dir + nm, c.gpu_idx, c.gpu_lvl);
      }
    }
    ec_shade_host(0);
    std::printf("far walk: %d pictures\n", shot);
  }
}

void endless_gpu_tests(ShaderGl& sg, const std::string& repo, const std::string& outdir) {
  std::string err;
  if (!read_file(repo + "/console/tests/shaders_vox/endless_view.ember", g_ecart)) { ok(false, "read endless_view.ember"); return; }
  std::printf("== endless worlds on the chip ==\n");
  // ---- 1. the chip draws what the processor draws, at home, 100 million blocks out and at negative places, and the picture is the same everywhere ----
  {
    const int64_t D[][2] = {{0, 0}, {100000000, -50000000}, {-3000000, -77777760}};
    int pairs = 0, bad = 0;
    double compile_ms = 0;
    for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3000)}) {
      std::vector<uint8_t> chip0, chip0l;
      for (const auto& d : D) {
        EPose p; p.yaw = yaw; p.dx = d[0]; p.dz = d[1];
        const std::string cart = ecart_for(p);
        const EPic g = epicture(sg, 1, cart, 1 << 30, err, true, &compile_ms), c = epicture(sg, 0, cart, 1 << 30, err);
        Diff df; int lb = 0;
        const bool m = g.good && c.good && chip_matches(g.idx, c.idx, &df) && (lvl_matches(g, c, &lb) || lb * 100 <= 23040);   // (the light of a far pixel on the horizon may differ in up to 1% of the picture: a ray of 480 blocks meets an edge differently by one rounding)
        ++pairs; if (!m) ++bad;
        std::printf("ENDLESS_CHIP yaw %lld place (%lld, %lld): chip vs processor %d px differ (%d inside a face), %d colours, light differs in %d px, ready %d/%d, copy equals window %d\n", (long long)yaw, (long long)d[0], (long long)d[1], df.total, df.interior, distinct_colours(g.idx), lb, g.ready, c.ready, g.copy_equal);
        ok(m && distinct_colours(g.idx) >= 6, "endless chip: the chip draws the processor's picture at (" + std::to_string(d[0]) + ", " + std::to_string(d[1]) + "), yaw " + std::to_string(yaw));
        ok(g.copy_equal == 1, "endless chip: the copy the chip draws from holds the window, piece by piece (" + std::to_string(d[0]) + ", " + std::to_string(d[1]) + ", yaw " + std::to_string(yaw) + ")");
        if (d[0] == 0) { chip0 = g.idx; chip0l = g.lvl; write_ppm_lit(outdir, "endless_chip_yaw" + std::to_string(yaw), g.idx, g.lvl); }
        else ok(g.idx == chip0 && g.lvl == chip0l, "endless chip: the chip's picture and light at (" + std::to_string(d[0]) + ", " + std::to_string(d[1]) + ") is the picture at home, to the bit (yaw " + std::to_string(yaw) + ")");
      }
    }
    std::printf("ENDLESS_COMPILE the twin's text compiled on this context %.1f ms for %d pictures' programs\n", compile_ms, pairs);
  }
  // ---- 1b. vox_skin in an endless world: a loose block shifts its picture by a hash of its TRUE place (vox_home added to the window's place), on the chip and on the processor alike.
  // The same land (it is made round the place) at home, 100 million blocks out and at negative places must look different in its loose pictures (the place is part of the hash), and the chip
  // must draw the processor's picture. Control: an author's own vox_skin that hashes the window's place without home draws the same picture everywhere (the seen difference is the home). ----
  {
    const std::string keep = g_ecart;
    auto skinned = [&](const std::string& base, bool raw_place) {
      bool f1 = false, f2 = false, f3 = false;
      std::string t = repl(base, "let c: i64 = vox_paint(h);", "let c: i64 = vox_skin(h, 1.2) & 15;", &f1);
      t = repl(t, "vox_block(DIRT, 1, 1, 0);", "vox_block(DIRT, 1, 1, 512);", &f2);
      t = repl(t, "vox_block(GRASS, 2, 2, 0);", "vox_block(GRASS, 2, 2, 512);", &f3);
      if (!(f1 && f2 && f3)) { std::fprintf(stderr, "endless skin cart: a line was not found\n"); std::exit(2); }
      if (raw_place)   // the author's own vox_skin, with the window's place and no home
        t += "\nfn vox_skin(h: Hit, calm: f32) -> i64 {\n    if (h.id == 0) { return 0; }\n    __vox_uv(h.u, h.v);\n    __vox_far(h.far);\n    return __vox_skin(h.id as i64 | ((h.side as i64) << 8) | ((h.y as i64) << 16), h.x as i64, h.z as i64, (calm * 1000.0 + 0.5) as i64);\n}\n"
             "fn vox_skin_light(s: i64) -> f32 { return ((8 + ((s >> 4) & 7)) << (s >> 7)) as f32 * 0.0625; }\n";
      return t;
    };
    int differ_from_home = 0, raw_same_as_home = 0, raw_loaded = 0, n = 0;
    for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2600)}) {
      std::vector<uint8_t> home_pic, raw_home;
      for (const int64_t d : {int64_t(0), int64_t(100000000), int64_t(-3000000)}) {
        EPose p; p.yaw = yaw; p.dx = d; p.dz = d == 0 ? 0 : -d / 2;
        g_ecart = skinned(keep, false);
        const std::string cart = ecart_for(p);
        const EPic g = epicture(sg, 1, cart, 1 << 30, err), c = epicture(sg, 0, cart, 1 << 30, err);
        Diff df; int lb = 0;
        const bool m = g.good && c.good && chip_matches(g.idx, c.idx, &df) && (lvl_matches(g, c, &lb) || lb * 100 <= 23040);
        ok(m && distinct_colours(g.idx) >= 5, "endless skin: the chip draws the processor's picture at (" + std::to_string(d) + "), yaw " + std::to_string(yaw));
        g_ecart = skinned(keep, true);
        const EPic gr = epicture(sg, 1, ecart_for(p), 1 << 30, err);
        if (d == 0) { home_pic = g.idx; raw_home = gr.idx; continue; }
        ++n; differ_from_home += g.idx != home_pic;
        if (gr.good) { ++raw_loaded; raw_same_as_home += gr.idx == raw_home; }
      }
    }
    g_ecart = keep;
    std::printf("ENDLESS_SKIN %d of %d pictures far from home differ from home's; control (no home in the hash): %d of %d are the same as home's\n", differ_from_home, n, raw_same_as_home, raw_loaded);
    ok(n > 0 && differ_from_home == n, "endless skin: the loose pictures depend on the true place (every far picture differs from home's)");
    ok(raw_loaded > 0 && raw_same_as_home == raw_loaded, "endless skin control: a hash of the window's place without home draws the same picture everywhere");
  }
  // ---- 2. the window's seam in view in every direction ----
  {
    int bad = 0, n = 0;
    for (int64_t yaw = 0; yaw < 4096; yaw += 512) {
      EPose p; p.dx = 256 * 3; p.dz = 256 * 2; p.px = 3; p.pz = 3; p.yaw = yaw;
      const std::string cart = ecart_for(p);
      const EPic g = epicture(sg, 1, cart, 1 << 30, err), c = epicture(sg, 0, cart, 1 << 30, err);
      Diff df; int lb = 0;
      const bool m = g.good && c.good && pic_matches(g, c, &df, &lb);
      ++n; if (!m) { ++bad; std::printf("  seam yaw %lld: %d px differ (%d inside a face)\n", (long long)yaw, df.total, df.interior); }
      write_ppm_lit(outdir, "endless_chip_seam_yaw" + std::to_string(yaw), g.idx, g.lvl);
    }
    ok(bad == 0, "endless chip: with the window's seam 3 blocks behind the eye the chip draws the processor's picture in 8 directions (" + std::to_string(bad) + " of " + std::to_string(n) + " differ)");
    // controls: one wrap of the chip's text left out (the wrap of the z column in the walk), the picture must be seen to be wrong at the seam
    int caught = 0;
    for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3072)}) {
      EPose p; p.dx = 256 * 3; p.dz = 256 * 2; p.px = 3; p.pz = 3; p.yaw = yaw;
      const std::string cart = ecart_for(p);
      edit_glsl({"ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & 255; uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc", "ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & ivec2(255, 1023); uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc"});
      const EPic g = epicture(sg, 1, cart, 1 << 30, err);
      edit_glsl({});
      const EPic c = epicture(sg, 0, cart, 1 << 30, err);
      if (g.good && c.good && !pic_matches(g, c)) ++caught;
    }
    ok(caught >= 1, "endless chip control: with the wrap of the column left out of the chip's text the seam is seen to be wrong (" + std::to_string(caught) + " of 4 directions)");
  }
  {   // the same for the wrap of the light's and corner shade's cells (e_vox_rawo): the colours are the same, the light is not
    int caught = 0, idx_same = 0;
    for (int64_t yaw : {int64_t(0), int64_t(1024), int64_t(2048), int64_t(3072)}) {
      EPose p; p.dx = 256 * 3; p.dz = 256 * 2; p.px = 3; p.pz = 3; p.yaw = yaw;
      const std::string cart = ecart_for(p);
      edit_glsl({"e_vox_tx((x + u_ve[0]) & 255, (z + u_ve[1]) & 255)", "e_vox_tx((x + u_ve[0]) & 255, (z + u_ve[1]))"});
      const EPic g = epicture(sg, 1, cart, 1 << 30, err);
      edit_glsl({});
      const EPic c = epicture(sg, 0, cart, 1 << 30, err);
      if (g.good && c.good && !pic_matches(g, c)) ++caught;
      if (g.good && c.good && chip_matches(g.idx, c.idx)) ++idx_same;
    }
    std::printf("ENDLESS_CONTROL the light's z wrap left out: caught in %d of 4 directions (the colours alone still matched in %d)\n", caught, idx_same);
    ok(caught >= 1, "endless chip control: with the wrap of the light's cells left out of the chip's text the light at the seam is seen to be wrong (" + std::to_string(caught) + " of 4)");
  }
  // ---- 2b. vox_see: the walk pass of its own (a text for an endless world, no aim), at the places and at the seam ----
  {
    int bad = 0, n = 0, pass_draws = 0;
    std::vector<uint8_t> home_idx, home_lvl;
    const int64_t D[][2] = {{0, 0}, {100000000, -50000000}, {-3000000, -77777760}};
    for (int64_t yaw : {int64_t(0), int64_t(1024)})
      for (const auto& d : D) {
        EPose p; p.see = true; p.yaw = yaw; p.dx = d[0]; p.dz = d[1];
        const std::string cart = ecart_for(p);
        const EPic g = epicture(sg, 1, cart, 1 << 30, err), c = epicture(sg, 0, cart, 1 << 30, err);
        Diff df; int lb = 0;
        const bool m = g.good && c.good && pic_matches(g, c, &df, &lb);
        ++n; if (!m) { ++bad; std::printf("  vox_see place (%lld, %lld) yaw %lld: %d px differ (%d inside a face), light %d; %s\n", (long long)d[0], (long long)d[1], (long long)yaw, df.total, df.interior, lb, err.c_str()); }
        if (yaw == 0) { if (d[0] == 0) { home_idx = g.idx; home_lvl = g.lvl; } else if (!(g.idx == home_idx && g.lvl == home_lvl)) { ++bad; std::printf("  vox_see: the picture at (%lld, %lld) is not the one at home\n", (long long)d[0], (long long)d[1]); } }
      }
    for (int64_t yaw = 0; yaw < 4096; yaw += 1024) {
      EPose p; p.see = true; p.dx = 256 * 3; p.dz = 256 * 2; p.px = 3; p.pz = 3; p.yaw = yaw;
      const std::string cart = ecart_for(p);
      const EPic g = epicture(sg, 1, cart, 1 << 30, err), c = epicture(sg, 0, cart, 1 << 30, err);
      ++n; if (!(g.good && c.good && pic_matches(g, c))) ++bad;
    }
    pass_draws = int(sg.see_draws());
    std::printf("ENDLESS_SEE %d pictures with vox_see, %d differ from the processor (the walk pass drew %d times)\n", n, bad, pass_draws);
    ok(bad == 0 && pass_draws > 0, "endless chip: vox_see (the walk pass of an endless world) draws the processor's picture at three places and at the seam");
    // control: the wrap left out of the walk pass's own text (it is the one text of kVoxGlsl, shared by the main walk): the picture must be wrong
    int caught = 0;
    for (int64_t yaw : {int64_t(0), int64_t(2048)}) {
      EPose p; p.see = true; p.dx = 256 * 3; p.dz = 256 * 2; p.px = 3; p.pz = 3; p.yaw = yaw;
      const std::string cart = ecart_for(p);
      edit_glsl({"ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & 255; uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc", "ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & ivec2(255, 1023); uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc"});
      const EPic g = epicture(sg, 1, cart, 1 << 30, err);
      edit_glsl({});
      const EPic c = epicture(sg, 0, cart, 1 << 30, err);
      if (g.good && c.good && !pic_matches(g, c)) ++caught;
    }
    ok(caught >= 1, "endless chip control: with the wrap left out of the walk pass of vox_see the picture is seen to be wrong (" + std::to_string(caught) + " of 2)");
    std::printf("ENDLESS_SEE_CONTROL (the wrap left out of the walk pass's text) caught %d of 2\n", caught);
  }
  // ---- 3. by pieces: after a lost context, and when the cart starts again ----
  {
    EPose p; p.yaw = 512;
    const std::string cart = ecart_for(p);
    const EPic g = epicture(sg, 1, cart, 1 << 30, err);
    ok(g.good && g.copy_equal == 1, "endless chip: the pieces are all up and the copy equals the window");
    ec_shade_host(1);
    ec_vox_gpu_reset();   // the host lost its textures
    int plans = 0;
    for (int k = 0; k < 12; ++k) { ec_tick(0); plans += plan_exec(sg, 1 << 30) > 0; }
    ok(plans >= 1 && endless_copy_equals(sg, ec_vox_info(7)), "endless chip: after a lost context the pieces go up again and the copy equals the window (" + std::to_string(plans) + " plans with ops)");
    std::vector<int> prog_of; Compared c; std::string e2;
    ok(draw_gpu(sg, prog_of, c, e2, nullptr) && c.gpu_idx == g.idx, "endless chip: and the picture after it is the one before");
    ec_shade_host(0);
    // the cart starts again, in another place, without the host being told: the world is new, the copies must be made again
    EPose q; q.yaw = 1024; q.dx = 70000000; q.dz = -123456;
    const std::string cart2 = ecart_for(q);
    const EPic g2 = epicture(sg, 1, cart2, 1 << 30, err, false), c2 = epicture(sg, 0, cart2, 1 << 30, err);
    ok(g2.good && c2.good && g2.copy_equal == 1 && pic_matches(g2, c2), "endless chip: when the cart starts again the copy equals the new window and the picture is the processor's");
  }
  // ---- 3b. the window slid far: a walk of 1 block a tick stops after 300, 700 and 1,100 blocks; the chip equals the processor, its copy equals the window, and its picture is the one of a world made fresh there ----
  {
    for (int stop : {300, 700, 1100}) {
      EPose w; w.walk = 256; w.stop = stop; w.yaw = 700;
      EPose f; f.px = 40 + stop; f.yaw = 700;
      const EPic g = epicture(sg, 1, ecart_for(w), 1 << 30, err), c = epicture(sg, 0, ecart_for(w), 1 << 30, err), fr = epicture(sg, 1, ecart_for(f), 1 << 30, err);
      Diff df; int lb = 0;
      const bool m = g.good && c.good && pic_matches(g, c, &df, &lb);
      const bool fresh = g.good && fr.good && g.idx == fr.idx && g.lvl == fr.lvl;
      std::printf("ENDLESS_SLID after %d blocks: chip vs processor %d px differ (light %d), copy equals window %d, chip equals a world made fresh there: %s, %d colours\n", stop, df.total, lb, g.copy_equal, fresh ? "yes" : "NO", distinct_colours(g.idx));
      ok(m && g.copy_equal == 1 && distinct_colours(g.idx) >= 5, "endless chip: after a walk of " + std::to_string(stop) + " blocks the chip draws the processor's picture and its pieces equal the window");
      ok(fresh, "endless chip: after a walk of " + std::to_string(stop) + " blocks the chip's picture is the one of a world made fresh there, to the bit");
    }
  }
  // ---- 4. a walk with a small upload budget: the near view ends where the land is ready ----
  {
    const int budget = std::getenv("EP_BUDGET") ? std::atoi(std::getenv("EP_BUDGET")) : 60000;   // (500,000 before a host could send parts of pieces: with them the copy does not lag at that, nor at 100,000)
    EPose p; p.yaw = 300; p.walk = 128;
    const std::string cart = ecart_for(p);
    const int kTicks = 70, kEvery = 5;
    auto run_chip = [&](std::vector<std::vector<uint8_t>>& pics, std::vector<int>& caps, std::vector<int>& live, int* ops_seen) {
      sg.clear_programs(); ec_shade_host(1); g_vox_budget = budget; ec_vox_gpu_reset();
      load_src(cart);
      std::vector<int> prog_of; int64_t u = 0;
      for (int t = 1; t <= kTicks; ++t) {
        ec_tick(0);
        if (t % kEvery == 0) {
          Compared c; std::string e;
          if (!draw_gpu(sg, prog_of, c, e, nullptr)) { ok(false, "endless chip walk: draw " + e); break; }
          pics.push_back(c.gpu_idx); caps.push_back(g_last_vend4); live.push_back(int(std::min<int64_t>(vox::ready_radius(&u), 128)));
        } else *ops_seen += plan_exec(sg, budget) > 0;
      }
      ec_shade_host(0);
    };
    std::vector<std::vector<uint8_t>> chip, chip_live, cpu;
    std::vector<int> caps, live, caps2, live2;
    int ops = 0, ops2 = 0;
    run_chip(chip, caps, live, &ops);
    vox::test_knob(7, 1);   // the control: the chip's calls keep the live ready count
    run_chip(chip_live, caps2, live2, &ops2);
    vox::test_knob(7, 0);
    // the processor, frame for frame, with the ready count the chip's call had
    ec_shade_host(0); sg.clear_programs(); load_src(cart);
    int idx = 0;
    for (int t = 1; t <= kTicks; ++t) {
      vox::g_test_ready_cap = (t % kEvery == 0 && idx < int(caps.size())) ? (caps[size_t(idx)] > 0 ? caps[size_t(idx)] : -1) : 0;
      ec_tick(0);
      if (t % kEvery == 0) { cpu.push_back(std::vector<uint8_t>(ec_framebuffer(), ec_framebuffer() + 23040)); ++idx; }
    }
    vox::g_test_ready_cap = 0;
    int lag = 0, bad = 0, badc = 0, worst = 0;
    for (size_t i = 0; i < chip.size() && i < cpu.size(); ++i) {
      lag += caps[i] < live[i];
      if (!chip_matches(chip[i], cpu[i])) { ++bad; const Diff dd = compare_pics(chip[i], cpu[i]); std::printf("  walk picture %zu: cap %d live %d: %d px differ (%d inside a face)\n", i, caps[i], live[i], dd.total, dd.interior); }
      if (i < chip_live.size() && caps[i] < live[i]) { const Diff d = compare_pics(chip_live[i], cpu[i]); if (d.total >= 10) ++badc; worst = std::max(worst, d.total); }
    }
    std::printf("ENDLESS_LAG budget %d: %zu pictures, the copy lagged the land in %d of them (ready cells %d..%d of the chip's calls, live %d..%d); %d differ from the processor; control (live count): %d differ, up to %d px\n",
                budget, chip.size(), lag, caps.empty() ? 0 : *std::min_element(caps.begin(), caps.end()), caps.empty() ? 0 : *std::max_element(caps.begin(), caps.end()),
                live.empty() ? 0 : *std::min_element(live.begin(), live.end()), live.empty() ? 0 : *std::max_element(live.begin(), live.end()), bad, badc, worst);
    ok(chip.size() == size_t(kTicks / kEvery) && lag >= 2, "endless chip walk: the upload budget made the copy lag the land (" + std::to_string(lag) + " pictures)");
    ok(bad == 0, "endless chip walk: with a small budget the chip's picture ends where its land is ready and equals the processor's (" + std::to_string(bad) + " differ)");
    ok(badc >= 1, "endless chip walk control: with the live ready count the unfinished pieces are seen (" + std::to_string(badc) + " pictures)");
  }
  // ---- 4b. a cart that asks both worlds (one a run): the bounded run draws with the text of a bounded world, and the chip and the processor agree in both ----
  {
    const std::string both = repl(g_ecart, "    vox_endless(1);", "    if (g_world == 1) { vox_endless(1); } else { vox_new(64, 32, 64); vox_box(at(0, 0, 0), at(63, 10, 63), STONE, -1); }");
    const std::string src = repl(both, "const STONE: i64 = 1;", "global g_world: i64 = 0;\nconst STONE: i64 = 1;");
    int good = 0;
    for (int w = 0; w < 2; ++w) {
      const std::string t = repl(src, "global g_world: i64 = 0;", "global g_world: i64 = " + std::to_string(w) + ";");
      const EPic g = epicture(sg, 1, t, 1 << 30, err, true), c = epicture(sg, 0, t, 1 << 30, err);
      const bool m = pic_matches(g, c);
      std::printf("ENDLESS_BOTH world %s: chip vs processor %s, %d colours, ready %d\n", w ? "endless" : "bounded", m ? "equal" : "DIFFER", distinct_colours(g.idx), g.ready);
      good += m && distinct_colours(g.idx) >= 3;
    }
    ok(good == 2, "endless chip: a cart that asks vox_new in one run and vox_endless in another is drawn right by the chip in both");
  }
  // ---- 5a. the example: console/examples/endless.ember draws with its shader on the chip, the same as the processor's shader, and with vox_draw where there is no chip ----
  {
    std::string ex;
    ok(read_file(repo + "/console/examples/endless.ember", ex), "endless example: read");
    // the water moves with frame(), and the chip's run and the processor's run draw at different frames (the chip waits for its upload): both are drawn at one time
    const std::string still = repl(ex, "frame() as f32 * 0.0167f", "5.0f");
    const std::string cpu_shader = repl(still, "if (gpu() > 0) {", "if (1 == 1) {");
    const EPic g = epicture(sg, 1, still, 1 << 30, err), c = epicture(sg, 0, cpu_shader, 1 << 30, err), v = epicture(sg, 0, ex, 1 << 30, err);
    Diff df; int lb = 0;
    if (!g.good || !c.good) std::printf("ENDLESS_EXAMPLE not drawn (chip %d, processor %d): %s\n", g.good ? 1 : 0, c.good ? 1 : 0, err.c_str());
    const bool m = g.good && c.good && pic_matches(g, c, &df, &lb);
    if (std::getenv("SHADER_GL_VERBOSE") && g.lvl.size() == 23040 && c.lvl.size() == 23040) { int sh = 0; for (size_t i = 0; i < 23040; ++i) if (std::abs(int(g.lvl[i]) - int(c.lvl[i])) > 2 && sh++ < 12) std::printf("  lvl diff at (%zu,%zu): chip idx %d lvl %d, cpu idx %d lvl %d\n", i % 160, i / 160, g.idx[i], g.lvl[i], c.idx[i], c.lvl[i]); }
    std::printf("ENDLESS_EXAMPLE chip vs processor's shader: %d px differ (%d inside a face), light differs in %d px, %d colours; vox_draw's picture has %d colours\n", df.total, df.interior, lb, distinct_colours(g.idx), distinct_colours(v.idx));
    ok(m && distinct_colours(g.idx) >= 4, "endless example: the chip draws what the processor's shader draws");
    ok(v.good && distinct_colours(v.idx) >= 3 && compare_pics(v.idx, g.idx).total > 1000, "endless example: without a chip vox_draw draws it (another picture)");
    write_ppm_lit(outdir, "endless_example_chip", g.idx, g.lvl); write_ppm_lit(outdir, "endless_example_cpu", c.idx, c.lvl); write_ppm_lit(outdir, "endless_example_voxdraw", v.idx, v.lvl);
    if (!outdir.empty()) {   // vox_draw (no chip) at four places of the land: the start, a snow top, a shore, a forest
      const int64_t PZ[][3] = {{300, 75, 0}, {188, 150, 0}, {196, 0, 1024}, {172, -10, 0}};
      for (int k = 0; k < 4; ++k) {
        std::string t = repl(ex, "global px: i64 = 100005200 * 256;", "global px: i64 = " + std::to_string(100000000 + PZ[k][0]) + " * 256;");
        t = repl(t, "(0 - 50002335) * 256", "(0 - 50000000 + " + std::to_string(PZ[k][1]) + ") * 256");
        t = repl(t, "global yaw: i64 = 1500;", "global yaw: i64 = " + std::to_string(PZ[k][2]) + ";");
        const EPic vv = epicture(sg, 0, t, 1 << 30, err);
        write_ppm_lit(outdir, "vd_" + std::to_string(k), vv.idx, vv.lvl);
      }
    }
  }
  // ---- 5b. pictures of a walk with the example (only with --out): the eye walks on, turning a little, the chip draws a picture every 6 ticks ----
  if (!outdir.empty()) {
    std::string ex;
    read_file(repo + "/console/examples/endless.ember", ex);
    ex = repl_all(repl_all(ex, "if (btn(0)) {", "if (frame() > 330) {"), "if (btn(3)) { yaw = yaw + 24; }", "if (frame() > 330) { yaw = yaw + 2; }");   // the land is made first (the first 330 ticks stand still), then the walk
    sg.clear_programs(); ec_shade_host(1); g_vox_budget = 500000; ec_vox_gpu_reset();
    if (load_src(ex)) {
      std::vector<int> prog_of; int n = 0;
      for (int t = 1; t <= 900; ++t) {
        ec_tick(0);
        if (t >= 330 && t % 6 == 0) {
          Compared c; std::string e;
          if (!draw_gpu(sg, prog_of, c, e, nullptr)) break;
          char nm[32];
          if (t % 24 == 0) { std::snprintf(nm, sizeof nm, "gpu_walk_%02d", n++); write_ppm_lit(outdir, nm, c.gpu_idx, c.gpu_lvl); }   // the sheet: every 24 ticks
          if (t <= 690) { std::snprintf(nm, sizeof nm, "gpu_gif_%02d", (t - 330) / 6); write_ppm_lit(outdir, nm, c.gpu_idx, c.gpu_lvl); }   // the animation: 60 pictures, 6 seconds at 10 a second
        } else plan_exec(sg, 500000);
      }
      std::printf("ENDLESS_WALK_PICTURES %d pictures written\n", n);
    }
    ec_shade_host(0);
  }
  // ---- 5. what it costs: the text of a bounded world against the twin, on this context ----
  {
    EPose p;
    const std::string cart = ecart_for(p);
    sg.clear_programs(); ec_shade_host(0);
    if (load_src(cart)) {
      const int n = ec_shader_count();
      for (int k = 0; k < n; ++k) {
        std::vector<std::string> names; std::vector<int> kinds; std::string e;
        const int nu = ec_shader_info(k, 0);
        for (int u = 0; u < nu; ++u) { names.push_back(ec_shader_uniform_name(k, u)); kinds.push_back(ec_shader_uniform_kind(k, u) == 0 ? 0 : 1); }
        const std::string text(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k)));
        double best = 1e9;
        for (int rep = 0; rep < 3; ++rep) { sg.clear_programs(); const double t0 = now_ms(); const int id = sg.add_program(0xABC000ull + uint64_t(k), text, names, kinds, e, {}); best = std::min(best, now_ms() - t0); if (id < 0) { std::printf("  compile failed: %s\n", e.c_str()); break; } }
        std::printf("ENDLESS_SIZE shader %d (%s): %zu bytes of GLSL, compiled in %.1f ms (best of 3)\n", k, ec_shader_info(k, 9) == 1 ? "twin for an endless world" : "bounded world", text.size(), best);
      }
      ok(n == 2, "endless chip: a cart that asks vox_endless has the shader twice (bounded text and twin)");
    }
  }
}

// ------------------------------------------------------------------------------------------------------------------------------
// before() and before_light(): the picture of the tick before (plan_GPU_SHADERS 10.11). The chip's run and the processor's run of the same cart, tick by tick:
// the colour and the light of every cell of every picture must be the same where whole numbers decide.
struct LastTick { std::vector<uint8_t> idx, lvl; std::vector<std::vector<uint32_t>> grids; };   // grids: the cells of each grid a shader fills (plan 10.12)
using LastHook = std::function<void(int, std::vector<int>&)>;   // before tick t is run (the second argument is the chip's list of programs: empty it when the programs are gone)

bool last_load(const std::string& src, int flags) {
  char* buf = ec_src_buffer(int(src.size()));
  std::memcpy(buf, src.data(), src.size());
  return ec_load(int(src.size()), flags) >= 0;
}
std::vector<LastTick> last_cpu(const std::string& src, int ticks, const LastHook& hook = nullptr) {
  std::vector<LastTick> out;
  ec_shade_host(0);
  if (!last_load(src, 1)) return out;
  std::vector<int> none;
  for (int t = 0; t < ticks; ++t) {
    if (hook) hook(t, none);
    ec_tick(0);
    LastTick f;
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* lp = ec_light_plane();
    const bool plane = ec_display()[2] != 0;
    f.idx.assign(fb, fb + 23040);
    f.lvl.resize(23040);
    for (int i = 0; i < 23040; ++i) f.lvl[size_t(i)] = plane ? lp[i] : 255;
    for (int g = 0; g < ec_shade_grid_count(); ++g) {
      const uint32_t* cells = ec_shade_grid_cells(g);
      f.grids.emplace_back(cells, cells + size_t(ec_shade_grid_info(g, 0)) * size_t(ec_shade_grid_info(g, 1)));
    }
    out.push_back(std::move(f));
  }
  return out;
}
// read_each false: the picture is not read back after each tick (what a host without Calm does), only after the last
std::vector<LastTick> last_gpu(ShaderGl& sg, const std::string& src, int ticks, const LastHook& hook = nullptr, bool read_each = true, std::string* why = nullptr) {
  std::vector<LastTick> out;
  sg.clear_programs();
  ec_shade_host(1);
  if (!last_load(src, 1)) { if (why) *why = "load"; return out; }
  std::vector<int> prog_of;
  const int old_mode = g_fuse_mode;
  for (int t = 0; t < ticks; ++t) {
    if (hook) hook(t, prog_of);
    ec_tick(0);
    g_fuse_mode = (read_each || t + 1 == ticks) ? 0 : 1;
    Compared r;
    std::string err;
    if (!draw_gpu(sg, prog_of, r, err, nullptr)) { if (why) *why = err; break; }
    if (g_fuse_mode == 1) { out.emplace_back(); continue; }
    LastTick f;
    f.idx = r.gpu_idx;
    f.lvl.resize(23040);
    const bool plane = ec_display()[2] != 0;
    for (int i = 0; i < 23040; ++i) f.lvl[size_t(i)] = plane ? r.gpu_lvl[size_t(i)] : 255;
    for (int g = 0; g < ec_shade_grid_count(); ++g) { f.grids.emplace_back(); if (!sg.read_grid(g, f.grids.back())) f.grids.back().clear(); }
    out.push_back(std::move(f));
  }
  g_fuse_mode = old_mode;
  ec_shade_host(0);
  return out;
}
struct LastCmp { int first = -1, cells = 0, ticks_bad = 0, compared = 0, gcells = 0; };   // gcells: cells of grids that differ
LastCmp last_compare(const std::vector<LastTick>& a, const std::vector<LastTick>& b, int light_tol = 0) {
  LastCmp c;
  if (a.size() != b.size()) { c.first = 0; c.cells = 1 << 30; return c; }
  for (size_t t = 0; t < a.size(); ++t) {
    if (a[t].idx.empty() || b[t].idx.empty()) continue;   // a tick whose picture was not read
    ++c.compared;
    int bad = 0;
    for (int i = 0; i < 23040; ++i)
      if (a[t].idx[size_t(i)] != b[t].idx[size_t(i)] || std::abs(int(a[t].lvl[size_t(i)]) - int(b[t].lvl[size_t(i)])) > light_tol) ++bad;
    if (a[t].grids.size() != b[t].grids.size()) bad += 1 << 20;
    else for (size_t g = 0; g < a[t].grids.size(); ++g) {
      if (a[t].grids[g].size() != b[t].grids[g].size()) { bad += 1 << 20; continue; }
      for (size_t i = 0; i < a[t].grids[g].size(); ++i) if (a[t].grids[g][i] != b[t].grids[g][i]) { ++bad; ++c.gcells; }
    }
    if (bad) { if (c.first < 0) c.first = int(t); c.cells += bad; ++c.ticks_bad; }
  }
  return c;
}
int last_lit(const LastTick& f) { int n = 0; for (uint8_t v : f.idx) n += v != 0; return n; }

// ------------------------------------------------------------------------------------------------------------------------------
// The sun map (console/tests/shaders_vox/sun_view.ember): vox_sun in the cart's tick, vox_sunlit in the shader. The chip draws what the processor draws: for eight directions of the light,
// after a dig, with two ticks in one picture and with one, after a lost context. Controls: the numbers of the picture before with the new texture, and a picture's rows not sent.
std::string sun_cart(const std::string& base, int x, int y, int z, int dig = 0) {
  std::string t = repl(base, "global g_sx: i64 = 600;", "global g_sx: i64 = " + std::to_string(x) + ";");
  t = repl(t, "global g_sy: i64 = 700;", "global g_sy: i64 = " + std::to_string(y) + ";");
  t = repl(t, "global g_sz: i64 = 250;", "global g_sz: i64 = " + std::to_string(z) + ";");
  if (dig) t = repl(t, "global g_dig: i64 = 0;", "global g_dig: i64 = " + std::to_string(dig) + ";");
  return t;
}
int shade_levels(const std::vector<uint8_t>& p) { int n = 0; for (int c = 9; c <= 14; ++c) n += count_of(p, c) > 40; return n; }
void sun_gpu_tests(ShaderGl& sg, gl::Gles2& table, const std::string& repo, const std::string& outdir) {
  std::string base, err;
  if (!read_file(repo + "/console/tests/shaders_vox/sun_view.ember", base)) { ok(false, "read sun_view.ember"); return; }
  static const int D[8][3] = {{600, 700, 250}, {-500, 800, 300}, {200, 600, -700}, {-300, 500, -800}, {900, 500, 0}, {0, 500, 900}, {-900, 450, 100}, {-400, 400, -400}};
  g_sun_skip = g_sun_old = false;
  g_vox_budget = 1 << 30;   // (the endless tests before leave 500,000 bytes a frame: a picture of this world of 786 KB would be drawn before all of it is on the chip)
  int worst = 0, shaded_dirs = 0;
  std::vector<uint8_t> first_cpu;
  for (int i = 0; i < 8; ++i) {
    const std::string src = sun_cart(base, D[i][0], D[i][1], D[i][2]);
    const auto C = picture(sg, 0, src, 6, err), G = picture(sg, 1, src, 6, err);
    ok(C.size() == 23040 && G.size() == 23040, "sun view " + std::to_string(i) + ": the pictures were made (" + err + ")");
    if (C.size() != 23040 || G.size() != 23040) continue;
    const Diff d = compare_pics(C, G);
    worst = std::max(worst, d.total);
    const int shade = count_of(C, 9) + count_of(C, 10) + count_of(C, 11);   // the darker levels
    shaded_dirs += shade > 150 && shade_levels(C) >= 2;
    std::printf("SUN_VIEW direction %d (%d %d %d): chip against processor %d px differ; levels 9..14: %d %d %d %d %d %d\n", i, D[i][0], D[i][1], D[i][2], d.total, count_of(C, 9), count_of(C, 10), count_of(C, 11), count_of(C, 12), count_of(C, 13), count_of(C, 14));
    ok(d.total * 1000 <= 23040 * 5, "sun view " + std::to_string(i) + ": the chip draws the processor's picture (<= 0.5%): " + std::to_string(d.total));
    write_ppm(outdir, "sun_view" + std::to_string(i) + ".chip", G); write_ppm(outdir, "sun_view" + std::to_string(i) + ".cpu", C);
    if (i == 0) first_cpu = C;
  }
  ok(shaded_dirs >= 6, "sun view: the shadows are in the picture for most directions (" + std::to_string(shaded_dirs) + " of 8)");
  // the dig: a pillar put in at tick 3 throws a shadow that was not there; chip and processor agree on it
  {
    const std::string a = sun_cart(base, 600, 700, 250), b = sun_cart(base, 600, 700, 250, 3);
    const auto A = picture(sg, 0, a, 40, err), CB = picture(sg, 0, b, 40, err), GB = picture(sg, 1, b, 40, err);
    const Diff change = compare_pics(A, CB), cg = compare_pics(CB, GB);
    std::printf("SUN_DIG the pillar changes %d px; chip against processor %d px\n", change.total, cg.total);
    ok(change.total > 150, "sun dig: the pillar and its shadow are in the picture (" + std::to_string(change.total) + " px)");
    ok(cg.total * 1000 <= 23040 * 5, "sun dig: the chip draws the processor's picture after the dig (<= 0.5%): " + std::to_string(cg.total));
    // control: the rows of the picture are not sent: the chip keeps the map without the pillar
    g_sun_skip = true;
    const auto GS = picture(sg, 1, b, 40, err);
    g_sun_skip = false;
    const Diff skip = compare_pics(CB, GS);
    std::printf("SUN_CONTROL rows not sent: %d px differ\n", skip.total);
    ok(skip.total * 1000 > 23040 * 5, "sun control: a picture whose rows were not sent is not the processor's picture (" + std::to_string(skip.total) + " px)");
    // control: the numbers of the picture before with the new texture
    const std::string c1 = sun_cart(base, 600, 700, 250), c2 = sun_cart(base, -500, 800, 300);
    { const auto P1 = picture(sg, 1, c1, 6, err); (void)P1; }
    g_sun_old = true;
    const auto GO = picture(sg, 1, c2, 6, err);
    g_sun_old = false;
    const auto CO = picture(sg, 0, c2, 6, err);
    const Diff old = compare_pics(CO, GO);
    std::printf("SUN_CONTROL old numbers with the new texture: %d px differ\n", old.total);
    ok(old.total * 1000 > 23040 * 5, "sun control: the numbers of the picture before with the new texture are not the processor's picture (" + std::to_string(old.total) + " px)");
  }
  // one tick to a picture, and the first tick shows no map yet; then the same after a lost context
  {
    const std::string src = sun_cart(base, 600, 700, 250);
    sg.clear_programs();
    ec_shade_host(1);
    ok(load_src(src), "sun ticks: the cart loads");
    std::vector<int> prog_of;
    Compared r;
    bool good = true;
    for (int t = 0; t < 40 && good; ++t) { ec_tick(0); good = draw_gpu(sg, prog_of, r, err, nullptr); }
    ok(good, "sun ticks: a picture after every tick (" + err + ")");
    ec_shade_host(0);
    const auto C = picture(sg, 0, src, 40, err);
    // the chip's picture is the one of the last tick: the world was ticked 40 times in both
    const Diff d = compare_pics(C, r.gpu_idx);
    ok(r.gpu_idx.size() == 23040 && d.total * 1000 <= 23040 * 5, "sun ticks: one picture a tick gives the processor's picture (<= 0.5%): " + std::to_string(d.total));
    // the context is lost: every row again
    sg.clear_programs();
    ec_shade_host(1);
    ok(load_src(src, 40), "sun lost context: the cart loads");
    std::vector<int> pr2; Compared r2;
    ok(draw_gpu(sg, pr2, r2, err, nullptr), "sun lost context: drawn before");
    { std::string e2; sg.destroy(); const bool back = sg.init(table, e2); ok(back, "sun lost context: the chip's context comes back (" + e2 + ")"); ec_vox_gpu_reset(); }
    ec_shade_host(1);
    pr2.clear(); Compared r3;
    ok(draw_gpu(sg, pr2, r3, err, nullptr), "sun lost context: drawn after (" + err + ")");
    const Diff d2 = compare_pics(r2.gpu_idx, r3.gpu_idx);
    ok(d2.total == 0 && r3.gpu_idx.size() == 23040, "sun lost context: the picture after is the picture before (" + std::to_string(d2.total) + " px differ)");
    ec_shade_host(0);
  }
}

// the sun map in an endless world: the endless test cart with its light taken from the map (the places are counted from home, the map from the home it was swept from)
std::string sun_endless_cart(const EPose& p) {
  std::string t = ecart_for(p);
  auto r = [&](const std::string& a, const std::string& b) { bool f = false; t = repl(t, a, b, &f); if (!f) { std::fprintf(stderr, "sun endless cart: no '%s'\n", a.c_str()); std::exit(2); } };
  r("    let s: f32 = vox_clear(h.at, sun, 64.0f);", "    let s: f32 = vox_sunlit(h);");
  r("    return lit(c, clamp(b as i64, 0, 100));", "    return lit(9 + ((s * 5.99f) as i64), 100);");
  r("fn tick() {\n    cls(0);", "fn tick() {\n    cls(0);\n    vox_sun(500, 800, 300);");
  return t;
}
void sun_endless_tests(ShaderGl& sg, const std::string& repo, const std::string& outdir) {
  std::string err;
  if (!read_file(repo + "/console/tests/shaders_vox/endless_view.ember", g_ecart)) { ok(false, "read endless_view.ember"); return; }
  struct Spot { const char* name; int64_t dx, dz, px, pz; };
  static const Spot spots[] = {{"in a piece", 0, 0, 40, 40}, {"before a seam", 0, 0, 47, 39}, {"after the seam", 0, 0, 48, 39}, {"100 million blocks away", 100000000, -100000000, 40, 40}, {"a negative place", -77777777, 55555555, 41, 42}};
  g_sun_skip = g_sun_old = false;
  for (const Spot& sp : spots) {
    EPose p; p.dx = sp.dx; p.dz = sp.dz; p.px = sp.px; p.pz = sp.pz; p.yaw = 300; p.pitch = -300;
    const std::string cart = sun_endless_cart(p);
    const EPic g = epicture(sg, 1, cart, 1 << 30, err, true), c = epicture(sg, 0, cart, 1 << 30, err);
    Diff d;
    const bool m = g.good && c.good && chip_matches(g.idx, c.idx, &d);
    int lit = 0; for (int k = 9; k <= 14; ++k) lit += count_of(c.idx, k) > 40;
    std::printf("SUN_ENDLESS %s: chip against processor %d px differ (%d inside a face), %d shade levels\n", sp.name, d.total, d.interior, lit);
    ok(m, std::string("sun endless ") + sp.name + ": the chip draws the processor's picture");
    ok(lit >= 2, std::string("sun endless ") + sp.name + ": there are shadows in the picture");
    write_ppm(outdir, std::string("sun_endless_") + std::to_string(&sp - spots) + ".chip", g.idx);
  }
  // a walk of 300 blocks: the window moves by pieces, the map is swept again and again from the home of the moment, and the calls keep the difference
  {
    EPose p; p.yaw = 300; p.pitch = -300; p.walk = 128;
    const std::string cart = sun_endless_cart(p);
    sg.clear_programs(); ec_shade_host(1); g_vox_budget = 1 << 30; ec_vox_gpu_reset();
    ok(load_src(cart), "sun endless walk: the cart loads");
    std::vector<int> prog_of;
    int compared = 0, bad = 0, worst = 0, home_moves = 0, ctl_bad = 0;
    int64_t home0x = 0, home0z = 0; vox::window_home(&home0x, &home0z);
    for (int t = 1; t <= 640; ++t) {
      ec_tick(0);
      plan_exec(sg, 1 << 30);
      if (t % 80 == 0) {
        Compared r, r2; std::string e;
        if (!draw_gpu(sg, prog_of, r, e, nullptr)) { ok(false, "sun endless walk: draw " + e); break; }
        g_sun_nohome = true; const bool again = draw_gpu(sg, prog_of, r2, e, nullptr); g_sun_nohome = false;   // the control: the same call with the map's home taken as the call's
        ec_shade_host(0);
        const std::vector<uint8_t> cpu(ec_framebuffer(), ec_framebuffer() + 23040);
        ec_shade_host(1);
        Diff d; const bool m = chip_matches(r.gpu_idx, cpu, &d);
        ++compared; bad += !m; worst = std::max(worst, d.total);
        if (again && !chip_matches(r2.gpu_idx, cpu)) ++ctl_bad;
        int64_t hx, hz; vox::window_home(&hx, &hz); home_moves += hx != home0x || hz != home0z; home0x = hx; home0z = hz;
        if (!m) std::printf("  sun endless walk: tick %d: %d px differ (%d inside a face)\n", t, d.total, d.interior);
      }
    }
    ec_shade_host(0);
    std::printf("SUN_ENDLESS_WALK %d pictures over 320 blocks (the window moved before %d of them): %d differ from the processor, worst %d px\n", compared, home_moves, bad, worst);
    ok(compared == 8 && bad == 0, "sun endless walk: the chip draws the processor's picture after every 40 blocks of a walk of 320");
    ok(home_moves >= 4, "sun endless walk: the window moved (" + std::to_string(home_moves) + " times)");
    std::printf("SUN_CONTROL no difference of homes: %d of %d pictures differ\n", ctl_bad, compared);
    ok(ctl_bad >= 3, "sun control: the map's home taken as the call's gives a wrong picture once the window has moved (" + std::to_string(ctl_bad) + " of " + std::to_string(compared) + ")");
  }
}

void last_tests(ShaderGl& sg, gl::Gles2& table, const std::string& repo, const std::string& outdir) {
  std::string drift, halves, gap, glow, ripples, fire, tunnel;
  ok(read_file(repo + "/console/tests/shaders/last_drift.ember", drift) && read_file(repo + "/console/tests/shaders/last_halves.ember", halves) && read_file(repo + "/console/tests/shaders/last_gap.ember", gap) &&
     read_file(repo + "/console/examples/shaders/glow_trail.ember", glow) && read_file(repo + "/console/tests/shaders/last_ripples.ember", ripples) &&
     read_file(repo + "/console/examples/shaders/fire.ember", fire) && read_file(repo + "/console/examples/shaders/tunnel.ember", tunnel), "before: the carts are readable");
  auto line = [&](const char* what, const LastCmp& c, int ticks) {
    std::printf("SHADER_GL before %s: %d pictures compared of %d ticks, %d cells differ in %d pictures (first at tick %d)\n", what, c.compared, ticks, c.cells, c.ticks_bad, c.first);
  };
  struct Run { const char* name; const std::string* src; int ticks; int tol; int cells; };   // cells: how many differing cells are allowed in all pictures (0 where whole numbers decide; the lamp of glow_trail is made of sin and dist, which differ in the last bit between a chip and the processor: 3 cells of 1.6 million)
  const Run runs[] = {{"drift", &drift, 70, 0, 0}, {"halves", &halves, 70, 0, 0}, {"gap", &gap, 70, 0, 0}, {"ripples", &ripples, 130, 0, 0}, {"fire", &fire, 70, 0, 0}, {"glow_trail", &glow, 70, 1, 50}, {"tunnel", &tunnel, 70, 1, 200}};
  for (const Run& r : runs) {
    std::string why;
    const auto cpu = last_cpu(*r.src, r.ticks);
    const auto gpu = last_gpu(sg, *r.src, r.ticks, nullptr, true, &why);
    ok(int(cpu.size()) == r.ticks && int(gpu.size()) == r.ticks, std::string("before ") + r.name + ": both runs went the whole way (" + why + ")");
    const LastCmp c = last_compare(cpu, gpu, r.tol);
    line(r.name, c, r.ticks);
    ok(c.compared == r.ticks && c.cells <= r.cells, std::string("before ") + r.name + ": chip equals processor, every cell of every one of " + std::to_string(r.ticks) + " pictures" + (r.cells ? " (within " + std::to_string(r.cells) + " cells)" : ""));
    // the picture has to be alive, or equality means nothing
    if (!cpu.empty()) ok(last_lit(cpu.back()) > 40, std::string("before ") + r.name + ": the last picture is not empty (" + std::to_string(last_lit(cpu.back())) + " cells)");
    if (!outdir.empty() && !cpu.empty()) write_ppm_lit(outdir, std::string("before_") + r.name + ".ppm", cpu.back().idx, cpu.back().lvl);
    // the controls: a chip that keeps no picture before, and a chip whose picture is read back after the last tick only, must be told apart / must still agree
    if (std::string(r.name) == "drift" || std::string(r.name) == "halves" || std::string(r.name) == "ripples" || std::string(r.name) == "gap") {
      sg.set_last_control(false);
      const auto bad = last_gpu(sg, *r.src, r.ticks);
      sg.set_last_control(true);
      const LastCmp cb = last_compare(cpu, bad, r.tol);
      line((std::string(r.name) + " (control: the chip keeps no picture before)").c_str(), cb, r.ticks);
      ok(cb.cells > 100, std::string("before ") + r.name + " control: a chip that never copies its picture is seen by the comparison");
    }
    if (std::string(r.name) == "halves") {
      const auto quiet = last_gpu(sg, *r.src, r.ticks, nullptr, false);
      ok(last_compare(cpu, quiet, 0).cells == 0, "before halves: without a read-back after each tick (no Calm) the chip is the same");
    }
  }
  // a cart restart, a hot swap and a lost context: the picture before is empty at the next tick, on both sides alike
  struct Event { const char* name; int kind; };
  for (const std::string* esrc : {&drift, &halves})
    for (const Event& ev : {Event{"cart restart", 0}, Event{"hot swap", 1}, Event{"lost context", 2}}) {
      const int at = 31;
      const std::string& src = *esrc;
      const int kind = ev.kind;
      auto cpu_hook = [&](int t, std::vector<int>&) {
        if (t != at) return;
        if (kind == 0) last_load(src, 1);
        else if (kind == 1) last_load(src, 0);
        else ec_shade_forget();
      };
      auto gpu_hook = [&](int t, std::vector<int>& prog_of) {
        if (t != at) return;
        if (kind == 0) { last_load(src, 1); sg.clear_programs(); prog_of.clear(); }
        else if (kind == 1) { last_load(src, 0); sg.clear_programs(); prog_of.clear(); }
        else { std::string err; sg.destroy(); const bool good = sg.init(table, err); ok(good, "before: the chip's context comes back (" + err + ")"); prog_of.clear(); ec_shade_forget(); }
      };
      const auto cpu = last_cpu(src, 70, cpu_hook);
      const auto gpu = last_gpu(sg, src, 70, gpu_hook);
      const LastCmp c = last_compare(cpu, gpu, 0);
      const std::string what = std::string(esrc == &drift ? "drift" : "halves") + ", " + ev.name;
      line(what.c_str(), c, 70);
      ok(c.compared == 70 && c.cells == 0, "before: " + what + ": the chip and the processor go on the same, cell by cell");
      if (esrc == &drift && int(cpu.size()) > at) {
        ok(last_lit(cpu[size_t(at) - 1]) >= 2 && last_lit(cpu[size_t(at)]) <= 2, "before: " + what + ": the tick after it saw nothing (" + std::to_string(last_lit(cpu[size_t(at) - 1])) + " lit cells before, " + std::to_string(last_lit(cpu[size_t(at)])) + " after)");
      }
    }
}

// The sprite sheet (`sget`): the tile map example redefines its water tile while it runs; the chip's picture equals the processor's in every one of 40 pictures, and
// a chip that never sends the changed rows is seen by the same comparison.
void sheet_tests(ShaderGl& sg, const std::string& repo) {
  std::string src;
  ok(read_file(repo + "/console/examples/shaders/tilemap.ember", src), "sget: the tile map example is readable");
  const int ticks = 40;
  const auto cpu = last_cpu(src, ticks);
  std::string why;
  const auto gpu = last_gpu(sg, src, ticks, nullptr, true, &why);
  ok(int(cpu.size()) == ticks && int(gpu.size()) == ticks, "sget: both runs went the whole way (" + why + ")");
  const LastCmp c = last_compare(cpu, gpu, 0);
  std::printf("SHADER_GL sget tile map: %d pictures compared of %d ticks, %d cells differ in %d pictures (first at tick %d)\n", c.compared, ticks, c.cells, c.ticks_bad, c.first);
  ok(c.compared == ticks && c.cells == 0, "sget: the chip's tile map equals the processor's in every cell of every picture (the sprite sheet changes at ticks 3, 11, 19)");
  sg.set_array_control(false);
  const auto bad = last_gpu(sg, src, ticks);
  sg.set_array_control(true);
  const LastCmp cb = last_compare(cpu, bad, 0);
  std::printf("SHADER_GL sget tile map (control: the changed rows are not sent): %d cells differ in %d pictures (first at tick %d)\n", cb.cells, cb.ticks_bad, cb.first);
  ok(cb.cells > 20, "sget control: a chip that does not send the changed sprite rows is seen by the comparison (" + std::to_string(cb.cells) + " cells)");
}

// Grids a shader fills (plan 10.12): the cells of every grid and the picture, chip against processor, tick by tick; a control whose two copies of a grid are never swapped; and the
// cart restarted, hot swapped and its context lost in the middle of a run.
void grid_tests(ShaderGl& sg, gl::Gles2& table, const std::string& repo, const std::vector<std::pair<std::string, int>>& carts) {
  for (const auto& cart : carts) {
    std::string src;
    ok(read_file(repo + cart.first, src), "grids: " + cart.first + " is readable");
    const int ticks = cart.second;
    std::string why;
    const auto cpu = last_cpu(src, ticks);
    const auto gpu = last_gpu(sg, src, ticks, nullptr, true, &why);
    const LastCmp c = last_compare(cpu, gpu, 0);
    const std::string nm = cart.first.substr(cart.first.find_last_of('/') + 1);
    std::printf("SHADER_GL grids %s: %d pictures compared of %d ticks, %d cells differ in %d pictures, %d of them in grids (first at tick %d)%s%s\n", nm.c_str(), c.compared, ticks, c.cells, c.ticks_bad, c.gcells, c.first, why.empty() ? "" : " ", why.c_str());
    ok(int(cpu.size()) == ticks && c.compared == ticks && c.cells == 0, "grids: " + nm + ": the chip and the processor agree on every cell of every grid and picture over " + std::to_string(ticks) + " ticks");
    ok(!cpu.empty() && !cpu.back().grids.empty() && std::any_of(cpu.back().grids[0].begin(), cpu.back().grids[0].end(), [](uint32_t v) { return v != 0; }), "grids: " + nm + ": the first grid is not empty at the end");
    sg.set_grid_control(false);
    const auto bad = last_gpu(sg, src, ticks);
    sg.set_grid_control(true);
    const LastCmp cb = last_compare(cpu, bad, 0);
    std::printf("SHADER_GL grids %s (control: the two copies are never swapped): %d cells differ in %d pictures, %d of them in grids (first at tick %d)\n", nm.c_str(), cb.cells, cb.ticks_bad, cb.gcells, cb.first);
    ok(cb.cells > 100 && cb.gcells > 0, "grids: " + nm + ": the control that never swaps the copies is seen by the comparison");
    const auto quiet = last_gpu(sg, src, ticks, nullptr, false);
    ok(quiet.size() == size_t(ticks) && last_compare({cpu.back()}, {quiet.back()}, 0).cells == 0, "grids: " + nm + ": a host that reads nothing back until the end shows the same last picture");
    const int at = std::min(31, ticks / 2);
    struct Ev { const char* name; int kind; };
    for (const Ev ev : {Ev{"cart restart", 0}, Ev{"hot swap", 1}, Ev{"lost context", 2}}) {
      auto cpu_hook = [&](int t, std::vector<int>&) {
        if (t != at) return;
        if (ev.kind == 0) last_load(src, 1);
        else if (ev.kind == 1) last_load(src, 0);
        else ec_shade_forget();
      };
      auto gpu_hook = [&](int t, std::vector<int>& prog_of) {
        if (t != at) return;
        if (ev.kind == 0) { last_load(src, 1); sg.clear_programs(); prog_of.clear(); }
        else if (ev.kind == 1) { last_load(src, 0); sg.clear_programs(); prog_of.clear(); }
        else { std::string err; sg.destroy(); const bool good = sg.init(table, err); ok(good, "grids: the chip's context comes back (" + err + ")"); prog_of.clear(); ec_shade_forget(); }
      };
      const auto ce = last_cpu(src, ticks, cpu_hook);
      const auto ge = last_gpu(sg, src, ticks, gpu_hook);
      const LastCmp cc = last_compare(ce, ge, 0);
      std::printf("SHADER_GL grids %s, %s at tick %d: %d cells differ in %d pictures (first at tick %d)\n", nm.c_str(), ev.name, at, cc.cells, cc.ticks_bad, cc.first);
      ok(int(ce.size()) == ticks && cc.compared == ticks && cc.cells == 0, "grids: " + nm + ": after a " + ev.name + " the chip and the processor go on the same, cell by cell");
    }
  }
}

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) if (std::string(argv[i]) == "--glsl-dump") { std::string repo = "."; for (int j = 1; j + 1 < argc; ++j) if (std::string(argv[j]) == "--repo") repo = argv[j + 1]; return glsl_dump(repo); }
  setenv("LP_NUM_THREADS", "1", 0);   // Mesa's software rasteriser on one thread: a picture of eight heavy passes then takes long enough to be slow
  std::string repo = ".", outdir;
  std::vector<std::string> carts;
  int ticks = 6, bench = 0, press = 0;
  bool only_endless = false, only_last = false, only_sun = false;
  std::string far_pics; int far_near = 0, far_view = 0, far_frames = 0, far_every = 2;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--repo" && i + 1 < argc) repo = argv[++i];
    else if (a == "--ticks" && i + 1 < argc) ticks = std::atoi(argv[++i]);
    else if (a == "--out" && i + 1 < argc) outdir = argv[++i];
    else if (a == "--cart" && i + 1 < argc) carts.push_back(argv[++i]);
    else if (a == "--bench" && i + 1 < argc) bench = std::atoi(argv[++i]);
    else if (a == "--only-endless") only_endless = true;
    else if (a == "--only-last") only_last = true;
    else if (a == "--only-sun") only_sun = true;
    else if (a == "--far-pictures" && i + 1 < argc) far_pics = argv[++i];
    else if (a == "--far-near" && i + 1 < argc) far_near = std::atoi(argv[++i]);
    else if (a == "--far-view" && i + 1 < argc) far_view = std::atoi(argv[++i]);
    else if (a == "--far-frames" && i + 1 < argc) far_frames = std::atoi(argv[++i]);
    else if (a == "--far-every" && i + 1 < argc) far_every = std::atoi(argv[++i]);
    else if (a == "--press" && i + 1 < argc) press = std::atoi(argv[++i]);   // a button mask, pressed on every 16th tick (a cart that shades only in play)
  }
  if (carts.empty()) {
    const std::string dir = repo + "/console/tests/shaders";
    if (DIR* d = opendir(dir.c_str())) {
      while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() > 6 && n.compare(n.size() - 6, 6, ".ember") == 0) carts.push_back(dir + "/" + n);
      }
      closedir(d);
    }
    carts.push_back(repo + "/console/carts/romis_castle.ember");
    carts.push_back(repo + "/console/carts/lantern_cross.ember");
    // the clear-water example and its six steps are compared too (chip against processor)
    for (const std::string sub : {"/console/examples/shaders/lagoon", "/console/examples/shaders"})
      if (DIR* d = opendir((repo + sub).c_str())) {
        while (dirent* e = readdir(d)) {
          const std::string n = e->d_name;
          if (n.compare(0, 6, "lagoon") == 0 && n.size() > 6 && n.compare(n.size() - 6, 6, ".ember") == 0) carts.push_back(repo + sub + "/" + n);
        }
        closedir(d);
      }
    std::sort(carts.begin(), carts.end());
  }
  Egl egl;
  std::string why;
  if (!egl.open(why) || !egl.make_context(why)) {
    const char* req = std::getenv("EMBER_REQUIRE_GL");
    if (req && req[0] == '1') { std::printf("shader_gl_test: FAIL: no OpenGL ES 3 context (%s) and EMBER_REQUIRE_GL=1\n", why.c_str()); return 1; }
    std::printf("shader_gl_test: SKIP: no OpenGL ES 3 context (%s)\n", why.c_str());
    return 77;
  }
  gl::Gles2 table;
  std::string missing;
  if (!table.load(&egl_loader, &egl, missing)) { std::printf("shader_gl_test: FAIL: missing GL entry points: %s\n", missing.c_str()); return 1; }
  g_real_u1f = table.Uniform1f; g_real_u1fv = table.Uniform1fv;
  table.Uniform1f = count_u1f; table.Uniform1fv = count_u1fv;   // (the table counts the calls the walk pass makes; see_skip_tests)
  ShaderGl sg;
  std::string err;
  if (!sg.init(table, err)) {
    const char* req = std::getenv("EMBER_REQUIRE_GL");
    std::printf("shader_gl_test: %s: %s\n", (req && req[0] == '1') ? "FAIL" : "SKIP", err.c_str());
    return (req && req[0] == '1') ? 1 : 77;
  }
  std::printf("GL %s\n", sg.version().c_str());
  if (void* f = egl.get_proc("glDrawBuffers")) sg.set_draw_buffers(reinterpret_cast<void (*)(int, const unsigned*)>(f));   // (the pass with clear blocks writes two targets)
  aim_rest(sg);
  if (!far_pics.empty()) { ec_set_backend(0); far_pictures(sg, repo, far_pics, far_near, far_view, far_frames, far_every); sg.destroy(); return 0; }
  if (const char* seq = std::getenv("SEQ")) {   // for development: SEQ=vox,see,skip,cairn,endless,sun runs only those sections, in that order (a leak of state from one into the next shows)
    ec_set_backend(0);
    for (std::string q = seq; !q.empty();) {
      const size_t c = q.find(','); const std::string w = q.substr(0, c); q = c == std::string::npos ? "" : q.substr(c + 1);
      if (w == "vox") vox_tests(sg, repo, outdir); else if (w == "cairn") { cairnlight_see_test(sg); cairnlight_views_test(sg); } else if (w == "see") see_tests(sg, repo); else if (w == "skip") see_skip_tests(sg, repo);
      else if (w == "glass") { glass_tests(sg, repo, outdir); shapes_endless_tests(sg, repo, true); } else if (w == "pace") hostile_tests(table, repo); else if (w == "endless") endless_gpu_tests(sg, repo, outdir); else if (w == "sun") sun_gpu_tests(sg, table, repo, outdir);
    }
    sg.destroy(); std::printf("shader_gl_test (seq): %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails); return g_fails ? 1 : 0;
  }
  if (only_sun) { ec_set_backend(0); sun_gpu_tests(sg, table, repo, outdir); sun_endless_tests(sg, repo, outdir); sg.destroy(); std::printf("shader_gl_test (sun only): %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails); return g_fails ? 1 : 0; }
  const std::vector<std::pair<std::string, int>> grid_carts = {{"/console/tests/shaders/grid_water.ember", 130}, {"/console/examples/shaders/pond.ember", 120}, {"/console/examples/shaders/sand.ember", 150}, {"/console/tests/shaders/grid_heat.ember", 60}, {"/console/tests/shaders/grid_neg.ember", 40}, {"/console/tests/shaders/grid_sprite.ember", 40}};
  if (only_last) { ec_set_backend(0); last_tests(sg, table, repo, outdir); sheet_tests(sg, repo); grid_tests(sg, table, repo, grid_carts); sg.destroy(); std::printf("shader_gl_test (before only): %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails); return g_fails ? 1 : 0; }
  if (only_endless) { ec_set_backend(0); endless_gpu_tests(sg, repo, outdir); far_gpu_tests(sg, repo); shapes_endless_tests(sg, repo, false); shapes_endless_tests(sg, repo, true); sg.destroy(); std::printf("shader_gl_test (endless only): %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails); return g_fails ? 1 : 0; }

  ec_set_backend(0);
  for (const std::string& path : carts) {
    std::string src;
    if (!read_file(path, src)) { ok(false, "read " + path); continue; }
    char* buf = ec_src_buffer(int(src.size()));
    std::memcpy(buf, src.data(), src.size());
    const double load0 = now_ms();
    const int rc = ec_load(int(src.size()), 1);
    const double load_ms = now_ms() - load0;   // the whole cart: parse, check, ThinIR, JIT and the Ember-to-GLSL step
    ok(rc >= 0, path + " loads (rc " + std::to_string(rc) + ")");
    if (rc < 0) { std::fprintf(stderr, "%s\n", ec_diag_ptr()); continue; }
    if (ec_shade_each_tick()) { std::printf("SHADER_GL cart=%s reads before() or fills grids: compared tick by tick in last_tests and grid_tests\n", path.substr(path.find_last_of('/') + 1).c_str()); continue; }
    sg.clear_programs();
    std::vector<int> prog_of;
    ec_shade_host(1);
    int t = 0;
    double compile_ms = 0;
    // two games that shade only in play (the moat of ROMI'S CASTLE, the river of LANTERN CROSS): A and START every 16th tick, 600 ticks, so the room or the lane is drawn
    const bool game = path.size() > 20 && (path.compare(path.size() - 19, 19, "/romis_castle.ember") == 0 || path.compare(path.size() - 20, 20, "/lantern_cross.ember") == 0);
    const int tk = (game && ticks == 6) ? 600 : ticks, pr = (game && !press) ? 80 : press;
    for (; t < tk; ++t) ec_tick((pr && t % 16 == 8) ? pr : 0);
    Compared r;
    err.clear();
    if (!draw_gpu(sg, prog_of, r, err, &compile_ms)) { ok(false, path + ": GPU draw: " + err); continue; }
    // the CPU way, from the same state
    ec_shade_host(0);
    const double c0 = now_ms();
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* lp = ec_light_plane();
    const uint8_t* disp = ec_display();
    r.cpu_ms = now_ms() - c0;
    for (int i = 0; i < 23040; ++i) {
      const int ci = fb[i], cl = disp[2] ? lp[i] : 255;
      if (ci != r.gpu_idx[size_t(i)]) ++r.idx_diff;
      const int gl_ = disp[2] ? r.gpu_lvl[size_t(i)] : 255;
      if (std::abs(cl - gl_) > 2) {
        ++r.lvl_big;
        if (r.lvl_big <= 5 && std::getenv("SHADER_GL_VERBOSE")) std::printf("  light differs at %d,%d: cpu %d gpu %d (idx %d)\n", i % 160, i / 160, cl, gl_, ci);
      }
    }
    const double pct_i = 100.0 * r.idx_diff / 23040.0, pct_l = 100.0 * r.lvl_big / 23040.0;
    std::printf("SHADER_GL cart=%s shades=%d colour_diff=%d (%.3f%%) light_diff=%d (%.3f%%) gpu_ms=%.2f cpu_ms=%.1f compile_ms=%.1f load_ms=%.1f glsl_bytes=%d\n",
                path.substr(path.find_last_of('/') + 1).c_str(), r.shades, r.idx_diff, pct_i, r.lvl_big, pct_l, r.gpu_ms, r.cpu_ms, compile_ms, load_ms,
                r.shades > 0 ? ec_shader_glsl_len(ec_shade_info(0, 0)) : 0);
    ok(r.shades > 0, path + ": the cart calls shade");
    ok(pct_i <= 0.5, path + ": colour within 0.5% of the CPU picture");
    ok(pct_l <= 0.5, path + ": light within 0.5% of the CPU picture");
    if (!outdir.empty()) {
      static const uint8_t* pal = ec_palette_rgba();
      for (int k = 0; k < 2; ++k) {
        const std::string name = outdir + "/" + path.substr(path.find_last_of('/') + 1) + (k ? ".cpu.ppm" : ".gpu.ppm");
        std::FILE* f = std::fopen(name.c_str(), "wb");
        if (!f) continue;
        std::fprintf(f, "P6\n160 144\n255\n");
        for (int i = 0; i < 23040; ++i) {
          const int idx = (k ? fb[i] : r.gpu_idx[size_t(i)]) & 15;
          std::fputc(pal[idx * 4], f); std::fputc(pal[idx * 4 + 1], f); std::fputc(pal[idx * 4 + 2], f);
        }
        std::fclose(f);
      }
      {   // the light plane the GPU made, as a grey picture (0..100 scaled to 0..255) and its mean
        std::FILE* f = std::fopen((outdir + "/" + path.substr(path.find_last_of('/') + 1) + ".gpu.light.pgm").c_str(), "wb");
        double sum = 0;
        if (f) std::fprintf(f, "P5\n160 144\n255\n");
        for (int i = 0; i < 23040; ++i) {
          const int l = std::min(100, int(r.gpu_lvl[size_t(i)]));
          sum += l;
          if (f) std::fputc(l * 255 / 100, f);
        }
        if (f) std::fclose(f);
        std::printf("SHADER_GL light plane mean %.1f of 100\n", sum / 23040.0);
      }
    }
    if (bench > 0) {
      ec_shade_host(1);
      std::vector<double> ms;
      for (int b = 0; b < bench; ++b) {
        Compared q;
        ec_tick(0);
        draw_gpu(sg, prog_of, q, err, nullptr);
        ms.push_back(q.gpu_ms);
      }
      std::sort(ms.begin(), ms.end());
      std::printf("SHADER_GL_BENCH cart=%s frames=%d p50_ms=%.2f p95_ms=%.2f\n", path.substr(path.find_last_of('/') + 1).c_str(), bench,
                  ms[ms.size() / 2], ms[size_t(double(ms.size()) * 0.95)]);
      ec_shade_host(0);
    }
  }
  // The control (plan 7): the comparison must be able to fail. The GPU draws ints.ember; the CPU draws the same cart with one operator
  // changed (a / 7 became a / 5). The two pictures have to differ by far more than the tolerance above.
  {
    std::string src;
    if (read_file(repo + "/console/tests/shaders/ints.ember", src)) {
      auto load_run = [&](const std::string& text) {
        char* buf = ec_src_buffer(int(text.size()));
        std::memcpy(buf, text.data(), text.size());
        const bool good = ec_load(int(text.size()), 1) >= 0;
        for (int t = 0; good && t < ticks; ++t) ec_tick(0);
        return good;
      };
      std::string mutated = src;
      const size_t at = mutated.find("a / 7");
      ok(at != std::string::npos, "control: the operator to change is in ints.ember");
      if (at != std::string::npos) {
        mutated.replace(at, 5, "a / 5");
        sg.clear_programs();
        std::vector<int> prog_of;
        Compared r;
        std::string e2;
        ec_shade_host(1);
        const bool g = load_run(src) && draw_gpu(sg, prog_of, r, e2, nullptr);
        ok(g, "control: the GPU draws ints.ember (" + e2 + ")");
        ec_shade_host(0);
        if (g && load_run(mutated)) {
          const uint8_t* fb = ec_framebuffer();
          int diff = 0;
          for (int i = 0; i < 23040; ++i) if (fb[i] != r.gpu_idx[size_t(i)]) ++diff;
          std::printf("SHADER_GL_CONTROL gpu(a / 7) against cpu(a / 5): %d pixels differ (%.1f%%)\n", diff, 100.0 * diff / 23040.0);
          ok(diff > 23040 / 20, "control: a changed operator is seen by the comparison");
        } else ok(false, "control: the changed cart loads");
      }
    }
  }
  program_cache_tests(table, repo);
  hostile_tests(table, repo);
  vox_tests(sg, repo, outdir);
  see_tests(sg, repo);
  see_skip_tests(sg, repo);
  glass_tests(sg, repo, outdir);
  cairnlight_see_test(sg);
  cairnlight_views_test(sg);
  endless_gpu_tests(sg, repo, outdir);
  sun_gpu_tests(sg, table, repo, outdir);
  sun_endless_tests(sg, repo, outdir);
  far_gpu_tests(sg, repo);
  shapes_endless_tests(sg, repo, false);
  shapes_endless_tests(sg, repo, true);
  fuse_tests(table, egl, sg, repo);
  last_tests(sg, table, repo, outdir);
  sheet_tests(sg, repo);
  grid_tests(sg, table, repo, grid_carts);
  sg.destroy();
  std::printf("shader_gl_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
