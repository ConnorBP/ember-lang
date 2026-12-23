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
#include <string>
#include <vector>

#include "ember_console.hpp"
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

bool draw_gpu(ShaderGl& sg, std::vector<int>& prog_of, Compared& r, std::string& err, double* compile_ms) {
  const int n = ec_shade_count();
  r.shades = n;
  std::vector<ShaderGl::CallDesc> calls(static_cast<size_t>(n));
  const uint8_t* disp = ec_display();
  bool any_vox = false;
  for (int i = 0; i < n; ++i) any_vox = any_vox || (ec_shader_info(ec_shade_info(i, 0), 1) & 16) != 0;
  if (any_vox) {   // the block world: the core plans, the host carries out
    const int nops = ec_vox_plan(1 << 30);
    std::vector<ShaderGl::VoxOp> ops(static_cast<size_t>(nops));
    for (int i = 0; i < nops; ++i) ops[size_t(i)] = {ec_vox_op(i, 0), ec_vox_op(i, 1), ec_vox_op(i, 2), ec_vox_op(i, 3)};
    ShaderGl::VoxFrame vf;
    vf.ops = ops.data(); vf.n_ops = nops; vf.cells = ec_vox_cells(); vf.display = ec_vox_info(7);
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
      prog_of[size_t(k)] = sg.add_program(h, std::string(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k))), names, kinds, err, anames);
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
    c.n_arrays = std::min(ec_shader_array_count(k), int(ShaderGl::CallDesc::kMaxArrays));
    for (int a = 0; a < c.n_arrays; ++a) { c.arr_id[a] = ec_shader_array_id(k, a); c.arr_data[a] = ec_shader_array_data(k, a); c.arr_len[a] = ec_shader_array_len(k, a); }
  }
  const double t0 = now_ms();
  if (!sg.render(ec_framebuffer(), ec_light_plane(), disp[2] != 0, calls.data(), n, err)) return false;
  r.gpu_idx.assign(23040, 0);
  r.gpu_lvl.assign(23040, 0);
  if (!sg.read_back(r.gpu_idx.data(), r.gpu_lvl.data())) { err = "read_back failed"; return false; }
  r.gpu_ms = now_ms() - t0;
  return true;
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
  sg.destroy();
  std::printf("shader_gl_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
