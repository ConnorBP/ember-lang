// shader_gl_test [--repo ROOT] [--ticks N] [--out DIR] [--cart FILE]... [--bench N]
// The @shader carts of console/tests/shaders drawn two ways and compared (docs/planning/plan_GPU_SHADERS.md 5.4, 7):
//   the CPU way: the core runs each shader function itself (ec_shade_host off, ec_framebuffer is complete);
//   the GPU way: ShaderGl draws the generated GLSL on a real OpenGL ES 3.0 context (EGL surfaceless, Mesa llvmpipe by default,
//   or the machine's GPU when EGL_PLATFORM / LIBGL_ALWAYS_SOFTWARE are not set), and the merged picture is read back.
// Rule of 5.4: colour at most 0.5% of the pixels differ; light at most 0.5% differ by more than 2 steps.
// Exit 77 (ctest SKIP) when no ES 3.0 context can be made; EMBER_REQUIRE_GL=1 turns that into exit 1.
#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "ember_console.hpp"
#include "display_core.hpp"
#include "display_gl.hpp"
#include "shader_gl.hpp"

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

int g_vox_budget = 1 << 30;   // bytes of world a frame may upload
int g_fuse_mode = 0;          // 0 as the host draws today; 1 the fused main's text, drawn unfused (u_fuse 0); 2 the fused main's text, fused when the frame allows

// The generated shader with the main of plan 7.3 D (the fused pass), made here from the packed result of today's main until the core writes it;
// a text that has `u_fuse` already is left as it is.
std::string fused_text(const std::string& g) {
  if (g.find("u_fuse") != std::string::npos) return g;
  const size_t m = g.rfind("void main() {");
  const size_t r0 = g.find("int v = e_", m);
  if (m == std::string::npos || r0 == std::string::npos) return g;
  const size_t r1 = g.find('(', r0);
  const std::string root = g.substr(r0 + 8, r1 - (r0 + 8));
  std::string head = g.substr(0, m);
  const size_t o = head.find("out vec4 o_col;");
  if (o == std::string::npos) return g;
  head.replace(o, 15,
      "layout(location = 0) out vec4 o_col;\nlayout(location = 1) out mediump vec4 o_idx;\nlayout(location = 2) out mediump vec4 o_lvl;\n"
      "uniform sampler2D u_fb, u_lp, u_hu, u_dz;\nuniform mediump sampler2D u_lut;\nuniform int u_fuse, u_plane, u_away;\nuniform float u_level;\n");
  const std::string main_text =
      "void main() {\n"
      "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
      "  int fb = 16, hu = 0;\n"
      "  if (u_fuse != 0) { fb = int(texelFetch(u_fb, p, 0).r * 255.0 + 0.5); if (u_away != 0) hu = int(texelFetch(u_hu, p, 0).r * 255.0 + 0.5); }\n"
      "  bool over = fb < 16;\n"
      "  int idx = fb, d16 = 65535, sidx = 0; float lvl = 255.0, slvl = 255.0;\n"
      "  if (!over || hu >= 16) {\n"
      "    float e_px = floor(gl_FragCoord.x) + u_view.x, e_py = floor(gl_FragCoord.y) + u_view.y;\n"
      "    int v = " + root + "(e_px, e_py);\n"
      "    if (v < 0) { o_col = vec4(16.0 / 255.0, 1.0, 1.0, 1.0); o_idx = vec4(0.0); o_lvl = vec4(0.0); return; }\n"
      "    int c = v & 15;\n"
      "    sidx = c < 8 ? ((u_pal0 >> (4 * c)) & 15) : ((u_pal1 >> (4 * (c - 8))) & 15);\n"
      "    int lb = (v >> 8) & 127;\n"
      "    slvl = lb > 0 ? float(lb - 1) : u_view.w;\n"
      "    int dp = (v >> 16) & 32767;\n"
      "    d16 = dp == 0 ? 65535 : dp - 1;\n"
      "    if (over) { vec4 z = texelFetch(u_dz, p, 0); if (int(z.r * 255.0 + 0.5) + 256 * int(z.a * 255.0 + 0.5) >= d16) over = false; }\n"
      "  }\n"
      "  if (over) { if (u_plane != 0) lvl = floor(texelFetch(u_lp, p, 0).r * 255.0 + 0.5); }\n"
      "  else { idx = sidx; lvl = slvl; }\n"
      "  if (u_fuse == 0) { o_col = vec4(float(idx) / 255.0, lvl / 255.0, float(d16 & 255) / 255.0, float(d16 >> 8) / 255.0); o_idx = vec4(0.0); o_lvl = vec4(0.0); return; }\n"
      "  o_idx = vec4(float(idx) / 255.0, 0.0, 0.0, 1.0);\n"
      "  o_lvl = vec4(lvl / 255.0, 0.0, 0.0, 1.0);\n"
      "  o_col = texture(u_lut, vec2((float(idx) + 0.5) / 16.0, ((lvl > 100.5 ? u_level : lvl) + 0.5) / 256.0));\n"
      "}\n";
  return head + main_text;
}

bool draw_gpu(ShaderGl& sg, std::vector<int>& prog_of, Compared& r, std::string& err, double* compile_ms) {
  const int n = ec_shade_count();
  r.shades = n;
  std::vector<ShaderGl::CallDesc> calls(static_cast<size_t>(n));
  const uint8_t* disp = ec_display();
  bool any_vox = false;
  for (int i = 0; i < n; ++i) any_vox = any_vox || (ec_shader_info(ec_shade_info(i, 0), 1) & 16) != 0;
  if (any_vox) {   // the block world: the core plans, the host carries out
    const int nops = ec_vox_plan(g_vox_budget);
    std::vector<ShaderGl::VoxOp> ops(static_cast<size_t>(nops));
    for (int i = 0; i < nops; ++i) ops[size_t(i)] = {ec_vox_op(i, 0), ec_vox_op(i, 1), ec_vox_op(i, 2), ec_vox_op(i, 3)};
    ShaderGl::VoxFrame vf;
    vf.ops = ops.data(); vf.n_ops = nops; vf.cells = ec_vox_cells(); vf.heights = ec_vox_heights(); vf.tops = ec_vox_tops(); vf.display = ec_vox_info(7);
    vf.look = ec_vox_look(); vf.look_ver = ec_vox_info(6);
    for (int d = 0; d < 3; ++d) vf.dims[d] = ec_vox_info(1 + d);
    vf.dims[3] = ec_vox_info(4);
    sg.vox_frame(vf);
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
        const uint64_t h = uint64_t(uint32_t(ec_shader_info(k, 2))) | (uint64_t(uint32_t(ec_shader_info(k, 3))) << 32);
      const double t0 = now_ms();
      std::string text(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k)));
      if (g_fuse_mode) text = fused_text(text);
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
    c.vcam = ec_shade_vcam(i);
    c.fuse_ok = g_fuse_mode == 2 && (ec_shader_info(k, 1) & 3) == 0;
    c.n_arrays = std::min(ec_shader_array_count(k), int(ShaderGl::CallDesc::kMaxArrays));
    for (int a = 0; a < c.n_arrays; ++a) { c.arr_id[a] = ec_shader_array_id(k, a); c.arr_data[a] = ec_shader_array_data(k, a); c.arr_len[a] = ec_shader_array_len(k, a); }
  }
  sg.set_away(ec_away_hu(), ec_away_dist());
  const double t0 = now_ms();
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

// Runs the world frames the way a host does (plan, carry out, draw) and checks the copy the next frame would draw from, byte for byte.
struct CopyCheck {
  int frames = 0, ready_frames = 0, mismatches = 0, first_bad_tick = -1;
  long long calls_at[128] = {}, bytes_at[128] = {};
};
bool exec_plan(ShaderGl& sg, int budget) {
  if (!ec_vox_info(0)) return true;
  const int nops = ec_vox_plan(budget);
  std::vector<ShaderGl::VoxOp> ops(static_cast<size_t>(nops));
  for (int i = 0; i < nops; ++i) ops[size_t(i)] = {ec_vox_op(i, 0), ec_vox_op(i, 1), ec_vox_op(i, 2), ec_vox_op(i, 3)};
  ShaderGl::VoxFrame vf;
  vf.ops = ops.data(); vf.n_ops = nops; vf.cells = ec_vox_cells(); vf.heights = ec_vox_heights(); vf.tops = ec_vox_tops(); vf.display = ec_vox_info(7);
  vf.look = ec_vox_look(); vf.look_ver = ec_vox_info(6);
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
  // a copy is ready only when its map of heights (u_vh, and the tops u_vt) is the core's too
  std::vector<uint8_t> map, tops;
  if (!sg.read_vox_map(copy, false, map) || !sg.read_vox_map(copy, true, tops) || !ec_vox_heights()) return false;
  if (map.size() != 256u * 320u * 4u || std::memcmp(map.data(), ec_vox_heights(), map.size()) != 0) return false;
  for (size_t i = 0; i < tops.size(); ++i) if (tops[i] != map[i * 4]) return false;
  return true;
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
    for (int pass = 0; pass < 3; ++pass) {   // 0 a small budget, 1 no limit, 2 no limit in the 128 x 48 x 128 world of the game
      const int budget = pass == 0 ? 30000 : (1 << 30);   // small: the three copies of the map of heights alone are 3 x 327 KB, sent over the first frames
      std::string src = src0;
      if (pass == 2) src = repl_all(repl_all(repl_all(src, "vox_new(64, 32, 64)", "vox_new(128, 48, 128)"), "63 | (3 << 8) | (63 << 16)", "127 | (3 << 8) | (127 << 16)"), "63 | (1 << 8) | (63 << 16)", "127 | (1 << 8) | (127 << 16)");
      g_vox_budget = budget;
      ec_shade_host(1);
      ok(load_src(src), "vox changes: the cart loads");
      ec_vox_gpu_reset();
      CopyCheck cc;
      int stale_snapshot_diffs = 0;
      std::vector<uint8_t> before;
      long long c0 = sg.vox_calls(), b0 = sg.vox_bytes();
      struct Step { int t; const char* what; long long calls = 0, bytes = 0; };
      Step steps[] = {{1, "new world"}, {20, "one block"}, {30, "small box"}, {40, "ball"}, {52, "lamp at night"}, {62, "box"}, {64, "unpack"}, {70, "lamp out"}, {80, "new world same size"}, {90, "new world, other size"}};
      for (int t = 1; t <= 110; ++t) {
        if (t == 20) before.assign(ec_vox_cells(), ec_vox_cells() + size_t(ec_vox_info(5)) * 2048);
        ec_tick(0);
        Compared r;
        if (!draw_gpu(sg, prog_of, r, err, nullptr)) { ok(false, "vox changes: draw at tick " + std::to_string(t) + ": " + err); break; }
        ++cc.frames;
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
      // let every copy catch up, then all three must equal the world
      for (int k = 0; k < 8; ++k) { g_vox_budget = 1 << 30; exec_plan(sg, 1 << 30); }
      int equal = 0;
      for (int c = 0; c < 3; ++c) equal += copy_equals_world(sg, c) ? 1 : 0;
      std::printf("VOX_CHANGES budget=%d frames=%d ready_frames=%d mismatches=%d copies_equal_world=%d/3 plans=%d calls_in_all=%d bytes_in_all=%d\n", budget, cc.frames, cc.ready_frames, cc.mismatches, equal,
                  ec_vox_stat(4), ec_vox_stat(2), ec_vox_stat(3));
      ok(cc.mismatches == 0, "vox changes (budget " + std::to_string(budget) + "): the copy drawn from equalled the world every frame it was reported ready (first bad tick " + std::to_string(cc.first_bad_tick) + ")");
      ok(cc.ready_frames >= (pass == 0 ? 25 : 100), "vox changes (budget " + std::to_string(budget) + "): the world was ready on most frames (" + std::to_string(cc.ready_frames) + " of " + std::to_string(cc.frames) + ")");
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
    int g_off = -1, g_fill = -1, g_ready = -1, g_after = -1, frames_to_ready = 0;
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
        if (ec_vox_info(8) == 1) { ec_tick(0); g_ready = int(ec_saves()[40]) - 100; frames_to_ready = t; break; }
      }
      ec_shade_host(0);
      ec_tick(0);
      g_after = int(ec_saves()[40]) - 100;
      g_vox_budget = 1 << 30;
    }
    std::printf("VOX_GPU_STATE gpu() host off %d, while filling %d, ready %d (after %d frames), host off again %d\n", g_off, g_fill, g_ready, frames_to_ready, g_after);
    ok(g_off == 0 && g_fill == 2 && g_ready == 1 && g_after == 0, "vox gpu(): 0 with the host off, 2 while the world is sent, 1 when it is there, 0 with the host off again");
    ok(frames_to_ready > 2, "vox gpu() control: the fill took more than a couple of frames at a budget of 6000 (" + std::to_string(frames_to_ready) + ")");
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
      {sd + "vox_smoke.ember", "", "", "", ""}, {vd + "sprites.ember", "", "", "", ""}, {vd + "sprites.ember", "global g_hud: i64 = 0;", "global g_hud: i64 = 1;", "rect(0, 0, 160, 144);", "rect(0, 0, 160, 14); rect(20, 100, 30, 20);"}, {vd + "view.ember", "", "", "", ""}};
  int fused_cases = 0, compared = 0;
  for (const Case& cs : cases) {
    std::string src;
    if (!read_file(cs.file, src)) { ok(false, "fused: read " + cs.file); continue; }
    if (!cs.from.empty()) { bool f = false; src = repl(src, cs.from, cs.to, &f); if (!f) { ok(false, "fused: edit of " + cs.file); continue; } }
    if (!cs.from2.empty()) { bool f = false; src = repl(src, cs.from2, cs.to2, &f); if (!f) { ok(false, "fused: second edit of " + cs.file); continue; } }
    const std::string tag = cs.file.substr(cs.file.find_last_of('/') + 1) + (cs.from.empty() ? "" : "+hud");
    ec_set_backend(0);
    if (!load_src(src)) { ok(false, "fused: " + tag + " loads"); continue; }
    ec_shade_host(1);
    for (int t = 0; t < 8; ++t) ec_tick(0);
    const uint8_t* disp = ec_display();
    if (ec_shade_count() != 1) { std::printf("FUSED %s: %d shade calls in the frame, skipped\n", tag.c_str(), ec_shade_count()); continue; }
    // each way draws the frame again from the same state; the display is fed as the host feeds it: set_override, draw with the core's picture
    auto window = [&](int mode, int level, bool pal_change, std::vector<uint8_t>& out, long long* fused_now) -> bool {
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
      st.level = level; st.plane = true; st.s = 3; st.fx = true;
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
      ++compared;
      if (variant == 0 && fb > 0) {   // control: the comparison sees a backlight that differs
        std::vector<uint8_t> D;
        if (window(2, level, true, D, nullptr)) ok(D != O, "fused control: " + tag + ": a palette taken over in the frame is seen by the comparison");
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

int main(int argc, char** argv) {
  std::string repo = ".", outdir;
  std::vector<std::string> carts;
  int ticks = 6, bench = 0;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--repo" && i + 1 < argc) repo = argv[++i];
    else if (a == "--ticks" && i + 1 < argc) ticks = std::atoi(argv[++i]);
    else if (a == "--out" && i + 1 < argc) outdir = argv[++i];
    else if (a == "--cart" && i + 1 < argc) carts.push_back(argv[++i]);
    else if (a == "--bench" && i + 1 < argc) bench = std::atoi(argv[++i]);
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
  ShaderGl sg;
  std::string err;
  if (!sg.init(table, err)) {
    const char* req = std::getenv("EMBER_REQUIRE_GL");
    std::printf("shader_gl_test: %s: %s\n", (req && req[0] == '1') ? "FAIL" : "SKIP", err.c_str());
    return (req && req[0] == '1') ? 1 : 77;
  }
  std::printf("GL %s\n", sg.version().c_str());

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
    sg.clear_programs();
    std::vector<int> prog_of;
    ec_shade_host(1);
    int t = 0;
    double compile_ms = 0;
    for (; t < ticks; ++t) ec_tick(0);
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
  vox_tests(sg, repo, outdir);
  fuse_tests(table, egl, sg, repo);
  sg.destroy();
  std::printf("shader_gl_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
