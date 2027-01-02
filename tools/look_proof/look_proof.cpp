// look_proof - today's screen look against cheaper ones: the cost of every pass and the difference of every picture.
//   look_proof --scenes FILE [--window] [--budget SECONDS] [--frames N] [--size WxH] [--ppm DIR] [--only a,b,...]
//   look_proof --scenes FILE --compare WxH[,WxH...] [--looks soft,glow,...] [--ppm DIR] [--variant built|five|cpu] [--against today]     (a PC job)
// How to build and run it: CMakeLists.txt. today/ is the display as it was before the cheaper look, kept so the two can always be
// compared; merged.inc (five passes) and halo_cpu.hpp in console/display (the halo on the processor, now the way the console draws) are two ways that were measured.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#define private public
#include "display_gl.hpp"
#include "today/today_gl.hpp"
#undef private
#include "halo_cpu.hpp"

using namespace ember::display;
typedef gl::GLuint GLuint;
typedef gl::GLint GLint;
typedef gl::GLsizei GLsizei;
typedef gl::GLenum GLenum;
#include "merged.inc"

static gl::Gles2 g;
struct Extra {
  void(EMBER_GLAPI* Finish)(void) = nullptr;
  void(EMBER_GLAPI* Flush)(void) = nullptr;
  void(EMBER_GLAPI* Enable)(GLenum) = nullptr;
  void(EMBER_GLAPI* Uniform1fv)(GLint, GLsizei, const float*) = nullptr;
  void(EMBER_GLAPI* Discard)(GLenum, GLsizei, const GLenum*) = nullptr;
} x;

static double now_ms() {
  static const double f = 1000.0 / (double)SDL_GetPerformanceFrequency();
  return (double)SDL_GetPerformanceCounter() * f;
}
static double cpu_ms(clockid_t c) { timespec t; clock_gettime(c, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static std::string read_line(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return "";
  char b[256] = {};
  const size_t n = std::fread(b, 1, sizeof b - 1, f);
  std::fclose(f);
  std::string s(b, n);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s;
}
static std::string g_devfreq;
static std::string mhz() { return g_devfreq.empty() ? "" : " gpu_mhz=" + std::to_string(std::atoll(read_line(g_devfreq + "/cur_freq").c_str()) / 1000000); }
static void gl_check(const std::string& where) {
  for (int i = 0; i < 8; ++i) {
    const GLenum e = g.GetError();
    if (!e) return;
    std::printf("GLERROR %s 0x%04x\n", where.c_str(), e);
  }
}
struct Stat { double mean = 0, p50 = 0, p95 = 0, max = 0; int n = 0; };
static Stat stat_of(std::vector<double> v) {
  Stat s;
  if (v.empty()) return s;
  std::sort(v.begin(), v.end());
  for (double d : v) s.mean += d;
  s.n = (int)v.size(); s.mean /= s.n; s.p50 = v[v.size() / 2]; s.p95 = v[std::min(v.size() - 1, v.size() * 95 / 100)]; s.max = v.back();
  return s;
}
static double g_deadline = 1e18;
static int g_frames = 60;
static bool late(const std::string& name) {
  if (now_ms() < g_deadline) return false;
  std::printf("SKIPPED %s (out of time)\n", name.c_str());
  return true;
}

// ------------------------------------------------------------------ scenes
struct Scene { std::string name; int level = 100; bool plane = false; uint8_t pal[64]; std::vector<uint8_t> fb, lp; };
static std::vector<Scene> load_scenes(const std::string& path) {
  std::vector<Scene> out;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return out;
  char magic[8]; uint32_t n = 0;
  if (std::fread(magic, 1, 8, f) == 8 && !std::memcmp(magic, "LOOKSCN1", 8) && std::fread(&n, 4, 1, f) == 1)
    for (uint32_t i = 0; i < n; ++i) {
      Scene s; char nm[48]; uint8_t lv[2];
      s.fb.resize(23040); s.lp.resize(23040);
      if (std::fread(nm, 1, 48, f) != 48 || std::fread(lv, 1, 2, f) != 2 || std::fread(s.pal, 1, 64, f) != 64 || std::fread(s.fb.data(), 1, 23040, f) != 23040 ||
          std::fread(s.lp.data(), 1, 23040, f) != 23040) break;
      nm[47] = 0; s.name = nm; s.level = lv[0]; s.plane = lv[1] != 0;
      out.push_back(s);
    }
  std::fclose(f);
  return out;
}

// ------------------------------------------------------------------ targets
struct Rect { int x, y, w, h; };
struct Fbo { GLuint fbo = 0, tex = 0; int w = 0, h = 0; };
static GLuint make_tex(int w, int h, GLenum filter, GLenum fmt = gl::RGBA, GLenum type = gl::UNSIGNED_BYTE) {
  GLuint t = 0;
  g.GenTextures(1, &t); g.BindTexture(gl::TEXTURE_2D, t);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, (GLint)filter); g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, (GLint)filter);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, (GLint)gl::CLAMP_TO_EDGE); g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, (GLint)gl::CLAMP_TO_EDGE);
  g.PixelStorei(gl::UNPACK_ALIGNMENT, 1);
  g.TexImage2D(gl::TEXTURE_2D, 0, (GLint)fmt, w, h, 0, fmt, type, nullptr);
  return t;
}
static Fbo make_fbo(int w, int h, GLenum filter, bool rgb565 = false) {
  Fbo f;
  f.w = w; f.h = h;
  g.ActiveTexture(gl::TEXTURE0);
  f.tex = rgb565 ? make_tex(w, h, filter, 0x1907, 0x8363) : make_tex(w, h, filter);   // RGB, UNSIGNED_SHORT_5_6_5
  g.GenFramebuffers(1, &f.fbo); g.BindFramebuffer(gl::FRAMEBUFFER, f.fbo);
  g.FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, f.tex, 0);
  if (g.CheckFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE) std::printf("FAIL framebuffer %dx%d\n", w, h);
  return f;
}
static void bare(const Fbo& to) {
  g.BindFramebuffer(gl::FRAMEBUFFER, to.fbo); g.Viewport(0, 0, to.w, to.h);
  g.ClearColor(11.0f / 255.0f, 14.0f / 255.0f, 20.0f / 255.0f, 1.0f); g.Clear(gl::COLOR_BUFFER_BIT);
}
static GLuint make_prog(const std::string& vs, const std::string& fs) {
  const double t0 = now_ms();
  GLuint s[2] = {0, 0};
  for (int i = 0; i < 2; ++i) {
    s[i] = g.CreateShader(i ? gl::FRAGMENT_SHADER : gl::VERTEX_SHADER);
    const char* p = i ? fs.c_str() : vs.c_str();
    g.ShaderSource(s[i], 1, &p, nullptr); g.CompileShader(s[i]);
    GLint ok = 0; g.GetShaderiv(s[i], gl::COMPILE_STATUS, &ok);
    if (!ok) { char log[4096] = {}; g.GetShaderInfoLog(s[i], sizeof log - 1, nullptr, log); std::printf("FAIL compile\n%s\n%s\n", p, log); std::exit(3); }
  }
  const GLuint id = g.CreateProgram();
  g.AttachShader(id, s[0]); g.AttachShader(id, s[1]); g.BindAttribLocation(id, 0, "a_pos"); g.BindAttribLocation(id, 1, "a_loc"); g.LinkProgram(id);
  GLint ok = 0; g.GetProgramiv(id, gl::LINK_STATUS, &ok);
  if (!ok) { char log[4096] = {}; g.GetProgramInfoLog(id, sizeof log - 1, nullptr, log); std::printf("FAIL link %s\n", log); std::exit(3); }
  std::printf("COMPILE %.1f ms\n", now_ms() - t0);
  return id;
}
static std::string swap_all(std::string s, const std::string& a, const std::string& b) {
  for (size_t i = 0; (i = s.find(a, i)) != std::string::npos; i += b.size()) s.replace(i, a.size(), b);
  return s;
}

// ------------------------------------------------------------------ round 2's looks: few passes, nothing set twice
// Units: 0 picture (index, level), 1 look-up table, 2 light plane, 3 T1 or the CPU's cells, 4 T2, 5 T3, 6 the halo.
struct Merged {
  DisplayGl* d = nullptr;           // the product's look: its table, its frame texture and its frame strips are used as they are
  GLuint p_cells = 0, p_emit = 0, p_one = 0, p_wide = 0, p_halo = 0, p_win = 0, p_flat = 0, c_win = 0, c_flat = 0;
  GLint at_one[2], at_k = -1, at_level[2], at_plane[2], at_ch[2], at_v[4], at_gap[4];
  GLuint t_in = 0, ring_cells[3] = {0, 0, 0}, ring_halo[3] = {0, 0, 0};
  Fbo t1, t2, t3, t4;
  HaloCpu cpu;
  std::vector<uint8_t> in = std::vector<uint8_t>(23040 * 2), hal = std::vector<uint8_t>(80 * 72 * 4);
  std::vector<uint32_t> cel = std::vector<uint32_t>(23040);
  int turn = 0, copies = 1;
  double cpu_ms = 0;
  GLint U(GLuint p, const char* n) { return g.GetUniformLocation(p, n); }
  void bind(int u, GLuint t) { g.ActiveTexture(gl::TEXTURE0 + (GLenum)u); g.BindTexture(gl::TEXTURE_2D, t); }
  void init(DisplayGl& dg) {
    d = &dg;
    std::string cell = std::string(today::glsl::kFS_EMIT);
    cell = cell.substr(0, cell.find("vec3 em("));         // HEAD + CELL
    cell = swap_all(cell, "uniform float u_level, u_plane;", "uniform float u_level, u_plane; uniform vec4 u_ch;");
    cell = swap_all(cell, "floor(texture2D(u_lvl, (cell + 0.5) / R).r * 255.0 + 0.5)", "floor(dot(texture2D(u_lvl, (cell + 0.5) / R), u_ch) * 255.0 + 0.5)");
    p_cells = make_prog(glsl::kVS, cell + kMCells); p_emit = make_prog(glsl::kVS, cell + kMEmit);
    p_one = make_prog(glsl::kVS, kMOne); p_wide = make_prog(glsl::kVS, kMWide); p_halo = make_prog(glsl::kVS, kMHalo);
    auto atlas = [](const char* fs) { return swap_all(swap_all(fs, "texture2D(u_cells, v_uv)", "texture2D(u_cells, v_cell)"), "vec2 v_uv;", "vec2 v_cell, v_uv;"); };
    p_win = make_prog(kMVs, atlas(glsl::kFS_WIN)); p_flat = make_prog(kMVs, atlas(glsl::kFS_FLAT));
    c_win = make_prog(glsl::kVS_WIN, glsl::kFS_WIN); c_flat = make_prog(glsl::kVS_WIN, glsl::kFS_FLAT);
    const GLuint cp[2] = {p_cells, p_emit}, wp[4] = {p_win, p_flat, c_win, c_flat};
    for (int i = 0; i < 2; ++i) {
      g.UseProgram(cp[i]); g.Uniform1i(U(cp[i], "u_idx"), 0); g.Uniform1i(U(cp[i], "u_lut"), 1); g.Uniform1i(U(cp[i], "u_lvl"), 2);
      at_level[i] = U(cp[i], "u_level"); at_plane[i] = U(cp[i], "u_plane"); at_ch[i] = U(cp[i], "u_ch");
    }
    for (int i = 0; i < 4; ++i) { g.UseProgram(wp[i]); g.Uniform1i(U(wp[i], "u_cells"), 3); if (!(i & 1)) g.Uniform1i(U(wp[i], "u_halo"), 6); at_v[i] = U(wp[i], "u_v"); at_gap[i] = U(wp[i], "u_gap"); }
    g.UseProgram(p_one); g.Uniform1i(U(p_one, "u_src"), 3); at_one[0] = U(p_one, "u_dir"); at_one[1] = U(p_one, "u_at");
    g.UseProgram(p_wide); g.Uniform1i(U(p_wide, "u_src"), 4);
    g.UseProgram(p_halo); g.Uniform1i(U(p_halo, "u_src"), 4); g.Uniform1i(U(p_halo, "u_c"), 5); at_k = U(p_halo, "u_k");
    t1 = make_fbo(240, 144, gl::NEAREST); t2 = make_fbo(160, 72, gl::NEAREST); t3 = make_fbo(40, 36, gl::LINEAR); t4 = make_fbo(80, 72, gl::LINEAR);
    t_in = make_tex(160, 144, gl::NEAREST, 0x190A);         // LUMINANCE_ALPHA
    for (int i = 0; i < 3; ++i) { ring_cells[i] = make_tex(160, 144, gl::NEAREST); ring_halo[i] = make_tex(80, 72, gl::LINEAR); }
    gl_check("merged init");
  }
  void look(const PresetDef& P) {                           // once a look
    double w1[5], w2[5];
    gauss9(P.sig1, w1); gauss9(P.sig2, w2);
    float a[5], b[5];
    for (int i = 0; i < 5; ++i) { a[i] = (float)w1[i]; b[i] = (float)w2[i]; }
    for (GLuint p : {p_one, p_wide, p_halo}) { g.UseProgram(p); x.Uniform1fv(U(p, "u_w[0]"), 5, a); if (p != p_one) x.Uniform1fv(U(p, "u_v[0]"), 5, b); }
  }
  void take() {                                             // the context after someone else used it
    d->bind_vertices();
    bind(0, t_in); bind(1, d->t_lut_); bind(2, t_in); bind(3, t1.tex); bind(4, t2.tex); bind(5, t3.tex); bind(6, t4.tex);
    g.ClearColor(0, 0, 0, 1);
  }
  static void into(const Fbo& f) { g.BindFramebuffer(gl::FRAMEBUFFER, f.fbo); g.Clear(gl::COLOR_BUFFER_BIT); }
  static void part(GLuint p, int px, int py, int w, int h) { g.UseProgram(p); g.Viewport(px, py, w, h); g.DrawArrays(gl::TRIANGLE_STRIP, 0, 4); }
  void window(int i, const PassPlan& pl, const Fbo& to, const Rect& r) {
    bare(to);
    if (d->has_border_) d->draw_border(to.w, to.h, r.x, r.y, r.w, r.h);
    const GLuint wp[4] = {p_win, p_flat, c_win, c_flat};
    const bool fx = pl.u_fx > 0;
    const double lit = 1 - (fx ? pl.u_gap : 0.0);
    g.UseProgram(wp[i]);
    g.Uniform2f(at_v[i], fx ? (float)pl.u_vig : 0.f, (float)pl.u_gain);
    g.Uniform4f(at_gap[i], (float)(1 / pl.u_s), (float)lit, (float)std::sqrt(lit), (float)(pl.u_k1 + pl.u_k2));
    g.Viewport(r.x, to.h - r.y - r.h, r.w, r.h);
    g.DrawArrays(gl::TRIANGLES, 4, d->n_verts_ - 4);
    g.ClearColor(0, 0, 0, 1);
  }
  void frame_gpu(const DrawState& st, const PresetDef& P, const uint8_t* fb, const uint8_t* plane, const Fbo& to, const Rect& r, bool uploaded = false) {
    const PassPlan pl = plan_passes(st, P, 0, st.fx && glows(d->lut_.data(), fb, st.level, plane));
    take();
    if (!uploaded) {
      if (plane) for (int i = 0; i < 23040; ++i) { in[2 * (size_t)i] = fb[i]; in[2 * (size_t)i + 1] = plane[i]; }
      else for (int i = 0; i < 23040; ++i) { in[2 * (size_t)i] = fb[i]; in[2 * (size_t)i + 1] = 255; }
      g.ActiveTexture(gl::TEXTURE0);
      g.TexSubImage2D(gl::TEXTURE_2D, 0, 0, 0, 160, 144, 0x190A, gl::UNSIGNED_BYTE, in.data());
    }
    into(t1);
    for (int i = 0; i < (pl.bloom ? 2 : 1); ++i) {
      g.UseProgram(i ? p_emit : p_cells);
      g.Uniform1f(at_level[i], (float)pl.u_level); g.Uniform1f(at_plane[i], plane ? 1.f : 0.f); g.Uniform4f(at_ch[i], 0, 0, 0, 1);
      if (i) part(p_emit, 160, 0, 80, 72); else part(p_cells, 0, 0, 160, 144);
    }
    if (pl.bloom) {
      into(t2);
      g.UseProgram(p_one); g.Uniform2f(at_one[0], 1, 0); g.Uniform2f(at_one[1], 0, 0); part(p_one, 0, 0, 80, 72);
      if (pl.wide) { g.Uniform2f(at_one[0], 0, 1); g.Uniform2f(at_one[1], 80, 0); part(p_one, 80, 0, 80, 72); into(t3); part(p_wide, 0, 0, 40, 36); }
      into(t4); g.UseProgram(p_halo); g.Uniform2f(at_k, (float)(pl.u_k1 / (pl.u_k1 + pl.u_k2)), (float)(pl.u_k2 / (pl.u_k1 + pl.u_k2))); part(p_halo, 0, 0, 80, 72);
    }
    window(pl.bloom ? 0 : 1, pl, to, r);
  }
  void frame_cpu(const DrawState& st, const PresetDef& P, const uint8_t* fb, const uint8_t* plane, const Fbo& to, const Rect& r) {
    const double t0 = now_ms();
    const bool lit = cpu.cells(d->lut_.data(), fb, st.level, plane, cel.data(), st.fx && (P.k1 > 0 || P.k2 > 0));
    const PassPlan pl = plan_passes(st, P, 0, lit);
    if (pl.bloom) cpu.halo(P, pl.u_k1, pl.u_k2, hal.data());
    cpu_ms = now_ms() - t0;
    d->bind_vertices();
    turn = (turn + 1) % copies;
    bind(3, ring_cells[turn]); g.TexSubImage2D(gl::TEXTURE_2D, 0, 0, 0, 160, 144, gl::RGBA, gl::UNSIGNED_BYTE, cel.data());
    if (pl.bloom) { bind(6, ring_halo[turn]); g.TexSubImage2D(gl::TEXTURE_2D, 0, 0, 0, 80, 72, gl::RGBA, gl::UNSIGNED_BYTE, hal.data()); }
    window(pl.bloom ? 2 : 3, pl, to, r);
  }
};
// the frame a shell of this window size draws round the picture: here only its place matters
static Rect screen_rect(int W, int H) {
  const int s = std::max(1, std::min(W / 160, H / 144));
  return {(W - 160 * s) / 2, (H - 144 * s) / 2, 160 * s, 144 * s};
}
static std::vector<uint8_t> read_px(const Fbo& f) {
  std::vector<uint8_t> v((size_t)f.w * f.h * 4);
  g.BindFramebuffer(gl::FRAMEBUFFER, f.fbo);
  g.PixelStorei(gl::PACK_ALIGNMENT, 1);
  g.ReadPixels(0, 0, f.w, f.h, gl::RGBA, gl::UNSIGNED_BYTE, v.data());
  return v;
}
static void write_ppm(const std::string& path, const std::vector<uint8_t>& px, int w, int h) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%d %d\n255\n", w, h);
  std::vector<uint8_t> row((size_t)w * 3);
  for (int y = h - 1; y >= 0; --y) { for (int i = 0; i < w; ++i) for (int c = 0; c < 3; ++c) row[(size_t)i * 3 + c] = px[((size_t)y * w + i) * 4 + c]; std::fwrite(row.data(), 1, row.size(), f); }
  std::fclose(f);
}

struct Diff { double sum[3] = {0, 0, 0}; int mx[3] = {0, 0, 0}; int64_t over1 = 0, over2 = 0, over4 = 0, n = 0; int at_x = 0, at_y = 0, worst = 0; };
static void add_diff(Diff& D, const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int W, int H, const Rect& r) {
  for (int y = 0; y < H; ++y) for (int i = 0; i < W; ++i) {
    const int ty = H - 1 - y;                          // from the top
    if (i < r.x || i >= r.x + r.w || ty < r.y || ty >= r.y + r.h) continue;
    const size_t o = ((size_t)y * W + i) * 4;
    int big = 0;
    for (int c = 0; c < 3; ++c) { const int d = std::abs((int)a[o + c] - (int)b[o + c]); D.sum[c] += d; D.mx[c] = std::max(D.mx[c], d); big = std::max(big, d); }
    ++D.n;
    if (big > 1) ++D.over1;
    if (big > 2) ++D.over2;
    if (big > 4) ++D.over4;
    if (big > D.worst) { D.worst = big; D.at_x = i; D.at_y = ty; }
  }
}
static bool in_list(const std::string& l, const std::string& s) { return l.empty() || ("," + l + ",").find("," + s + ",") != std::string::npos; }

int main(int argc, char** argv) {
  bool window = false;
  double budget = 0;
  std::string scenes_f, ppm, only, compare, looks = "off,crisp,soft,glow", variant = "built", against = "today";
  int win_w = 720, win_h = 720;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--window") window = true;
    else if (a == "--scenes") scenes_f = next();
    else if (a == "--ppm") ppm = next();
    else if (a == "--only") only = next();
    else if (a == "--compare") compare = next();
    else if (a == "--looks") looks = next();
    else if (a == "--variant") variant = next();
    else if (a == "--against") against = next();
    else if (a == "--frames") g_frames = std::max(6, std::atoi(next().c_str()));
    else if (a == "--budget") budget = std::atof(next().c_str());
    else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &win_w, &win_h);
    else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
  }
  const double start = now_ms();
  if (budget > 0) g_deadline = start + budget * 1000;
  const std::vector<Scene> scenes = load_scenes(scenes_f);
  if (scenes.empty()) { std::printf("FAIL no scenes in '%s'\n", scenes_f.c_str()); return 1; }
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::printf("FAIL SDL_Init: %s\n", SDL_GetError()); return 1; }
  SDL_version sv;
  SDL_GetVersion(&sv);
  std::printf("INFO sdl=%d.%d.%d video=%s\n", sv.major, sv.minor, sv.patch, SDL_GetCurrentVideoDriver());
  // the same context request as console/native/pocket_sdl_gl.cpp
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8); SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8); SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_Window* win = SDL_CreateWindow("look_proof", 0, 0, win_w, win_h, SDL_WINDOW_OPENGL | (window ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
  if (!win) { std::printf("FAIL window: %s\n", SDL_GetError()); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(win);
  if (!ctx) { std::printf("FAIL context: %s\n", SDL_GetError()); return 1; }
  SDL_GL_MakeCurrent(win, ctx);
  if (window) SDL_GL_GetDrawableSize(win, &win_w, &win_h);
  auto get = [](const char* n, void*) -> void* { return SDL_GL_GetProcAddress(n); };
  std::string missing;
  if (!g.load(get, nullptr, missing)) { std::printf("FAIL missing GLES2: %s\n", missing.c_str()); return 1; }
#define LX(name, sym) x.name = reinterpret_cast<decltype(x.name)>(SDL_GL_GetProcAddress(sym))
  LX(Finish, "glFinish"); LX(Flush, "glFlush"); LX(Enable, "glEnable"); LX(Uniform1fv, "glUniform1fv"); LX(Discard, "glDiscardFramebufferEXT");
  auto S = [](GLenum e) { const uint8_t* p = g.GetString(e); return std::string(p ? (const char*)p : "?"); };
  for (const char* p : {"/sys/class/devfreq/ff400000.gpu", "/sys/class/devfreq/gpu"})
    if (g_devfreq.empty() && !read_line(std::string(p) + "/cur_freq").empty()) g_devfreq = p;
  GLint db[3] = {0, 0, 0};
  g.BindFramebuffer(gl::FRAMEBUFFER, 0);
  g.GetIntegerv(0x0D56, &db[0]); g.GetIntegerv(0x0D57, &db[1]); g.GetIntegerv(0x80A9, &db[2]);   // depth bits, stencil bits, samples
  std::printf("INFO renderer=%s\nINFO version=%s\nINFO drawable=%dx%d window_depth=%d stencil=%d samples=%d discard=%d%s\n", S(gl::RENDERER).c_str(), S(gl::VERSION).c_str(), win_w, win_h, db[0], db[1], db[2], x.Discard ? 1 : 0, mhz().c_str());

  today::DisplayGl old;
  DisplayGl dg;
  std::string err;
  if (!old.init(g, err) || !dg.init(g, err)) { std::printf("FAIL DisplayGl: %s\n", err.c_str()); return 1; }
  static Merged mg;
  mg.init(dg);
  auto set_look = [&](const uint8_t* pal, const PresetDef& P) { old.set_palette(pal); old.set_look(P, 0); dg.set_palette(pal); dg.set_look(P, 0); mg.look(P); };
  set_look(scenes[0].pal, kPresets[kDefaultPreset]);
  // one frame of a scene, the way `v` draws it: today, built (the display as it is in this tree), five (five passes), cpu (the halo on the CPU)
  auto frame = [&](const std::string& v, const Scene& s, const DrawState& st, const PresetDef& P, const Fbo& to, const Rect& r) {
    const uint8_t* lp = st.plane ? s.lp.data() : nullptr;
    if (v == "today") { old.draw(st, s.fb.data(), lp); old.present(to.fbo, to.w, to.h, r.x, r.y, r.w, r.h, true); }
    else if (v == "five") mg.frame_gpu(st, P, s.fb.data(), lp, to, r);
    else if (v == "fed") mg.frame_gpu(st, P, s.fb.data(), lp, to, r, true);
    else if (v == "cpu") mg.frame_cpu(st, P, s.fb.data(), lp, to, r);
    else { dg.draw(st, s.fb.data(), lp); dg.present(to.fbo, to.w, to.h, r.x, r.y, r.w, r.h, true); }
  };

  // ================================================================ pictures
  if (!compare.empty()) {
    size_t i = 0;
    while (i < compare.size()) {
      int W = 0, H = 0, used = 0;
      if (std::sscanf(compare.c_str() + i, "%dx%d%n", &W, &H, &used) < 2) break;
      i += (size_t)used + 1;
      const Fbo a = make_fbo(W, H, gl::NEAREST), b = make_fbo(W, H, gl::NEAREST);
      const Rect r = screen_rect(W, H);
      std::vector<uint32_t> px((size_t)W * H, 0xff302820u);
      old.set_border(px.data(), W, H); dg.set_border(px.data(), W, H);
      for (const char* ln : {"off", "crisp", "soft", "glow"}) {
        if (!in_list(looks, ln)) continue;
        int look = 0;
        parse_look(ln, look);
        for (int mode = 0; mode < 3; ++mode) {         // as it is; Calm (half the glow, a flash gain); a dim backlight
          Diff all;
          std::string worst;
          for (const Scene& s : scenes) {
            set_look(s.pal, preset_for_look(look));
            DrawState st;
            st.level = mode == 2 ? s.level * 35 / 100 : s.level; st.plane = s.plane; st.s = r.w / 160; st.fx = look != kLookOff;
            st.glow = mode == 1 ? 0.5 : 1; st.gain = mode == 1 ? 0.62 : 1;
            frame(against, s, st, preset_for_look(look), a, r);
            const std::vector<uint8_t> pa = read_px(a);
            frame(variant, s, st, preset_for_look(look), b, r);
            const std::vector<uint8_t> pb = read_px(b);
            Diff one;
            add_diff(one, pa, pb, W, H, r);
            if (one.worst > all.worst) { all.worst = one.worst; all.at_x = one.at_x; all.at_y = one.at_y; worst = s.name; }
            for (int c = 0; c < 3; ++c) { all.sum[c] += one.sum[c]; all.mx[c] = std::max(all.mx[c], one.mx[c]); }
            all.over1 += one.over1; all.over2 += one.over2; all.over4 += one.over4; all.n += one.n;
            if (only == "scenes")
              std::printf("  %-24s %-5s max %d mean %.3f over1 %.3f%% over2 %.3f%% at %d,%d\n", s.name.c_str(), ln, one.worst, (one.sum[0] + one.sum[1] + one.sum[2]) / (3.0 * one.n), one.over1 * 100.0 / one.n, one.over2 * 100.0 / one.n, one.at_x, one.at_y);
            if (!ppm.empty() && mode == 0) {
              const std::string base = ppm + "/" + s.name + "_" + ln + "_" + std::to_string(W) + "x" + std::to_string(H);
              write_ppm(base + "_" + against + ".ppm", pa, W, H); write_ppm(base + "_" + variant + ".ppm", pb, W, H);
            }
          }
          std::printf("DIFF %4dx%-4d s=%d %-5s %-5s largest R %d G %d B %d  mean R %.3f G %.3f B %.3f  pixels off by >1 %.3f%% >2 %.4f%% >4 %.4f%%  worst %s at %d,%d\n", W, H, r.w / 160, ln,
                      mode == 0 ? "plain" : mode == 1 ? "calm" : "dim", all.mx[0], all.mx[1], all.mx[2], all.sum[0] / all.n, all.sum[1] / all.n, all.sum[2] / all.n, all.over1 * 100.0 / all.n,
                      all.over2 * 100.0 / all.n, all.over4 * 100.0 / all.n, worst.c_str(), all.at_x, all.at_y);
          std::fflush(stdout);
        }
      }
      gl_check("compare");
    }
  }

  // ================================================================ times
  if (compare.empty()) {
    const Fbo out[2] = {make_fbo(win_w, win_h, gl::NEAREST), make_fbo(win_w, win_h, gl::NEAREST)};   // RGBA8 stand-ins for the window's two buffers
    const Fbo out16[2] = {make_fbo(win_w, win_h, gl::NEAREST, true), make_fbo(win_w, win_h, gl::NEAREST, true)};
    const Rect r = screen_rect(win_w, win_h);
    std::vector<uint32_t> px((size_t)win_w * win_h, 0xff302820u);
    old.set_border(px.data(), win_w, win_h); dg.set_border(px.data(), win_w, win_h);
    DrawState st;
    st.s = r.w / 160;
    std::printf("INFO picture=%dx%d scale=%d\n", r.w, r.h, st.s);
    const PresetDef& soft = kPresets[kDefaultPreset];
    auto find = [&](const char* n) -> const Scene& { for (const Scene& s : scenes) if (s.name == n) return s; return scenes[0]; };
    auto show = [&](const std::string& v, const Scene& s, const Fbo& to) { st.level = s.level; st.plane = s.plane; frame(v, s, st, soft, to, r); };
    // K times f and one wait. each = what one more costs; thread and process = the processor time of one, here and in the driver's threads too
    auto pass = [&](const std::string& name, int K, const std::function<void(int)>& f) {
      if (!in_list(only, "passes") || late(name)) return;
      f(0); f(1); x.Finish();
      std::vector<double> one, many, th, pr;
      for (int i = 0; i < 7; ++i) {
        double a = now_ms(); f(0); x.Finish(); one.push_back(now_ms() - a);
        a = now_ms(); const double t = cpu_ms(CLOCK_THREAD_CPUTIME_ID), p = cpu_ms(CLOCK_PROCESS_CPUTIME_ID);
        for (int k = 0; k < K; ++k) f(k);
        th.push_back((cpu_ms(CLOCK_THREAD_CPUTIME_ID) - t) / K); x.Finish(); many.push_back(now_ms() - a); pr.push_back((cpu_ms(CLOCK_PROCESS_CPUTIME_ID) - p) / K);
      }
      const double a = stat_of(one).p50, b = stat_of(many).p50;
      std::printf("PASS %-46s each=%6.3f ms  alone+wait=%6.3f  cpu thread=%.3f process=%.3f ms\n", name.c_str(), (b - a) / (K - 1), a, stat_of(th).p50, stat_of(pr).p50);
      std::fflush(stdout);
      gl_check(name);
    };
    const Scene& busy = find("blaze_maze_t1500");
    set_look(busy.pal, soft);
    show("built", busy, out[0]); show("five", busy, out[0]); show("cpu", busy, out[0]);

    // ---- what makes a pass dear for the processor: one thing more at a time
    const Fbo half[2] = {make_fbo(80, 72, gl::LINEAR), make_fbo(80, 72, gl::LINEAR)}, small[2] = {make_fbo(160, 144, gl::NEAREST), make_fbo(160, 144, gl::NEAREST)};
    const std::string kv = glsl::kVS;
    const GLuint a1 = make_prog(kv, "precision mediump float; uniform vec4 u_c; void main() { gl_FragColor = u_c; }");
    const GLuint a2 = make_prog(kv, "precision mediump float; uniform vec4 u_c; void main() { gl_FragColor = u_c.bgra; }");
    const GLuint rd = make_prog(kv, "precision mediump float; uniform sampler2D u_t; void main() { gl_FragColor = texture2D(u_t, gl_FragCoord.xy * 0.01); }");
    const GLint ac = g.GetUniformLocation(a1, "u_c"), bc = g.GetUniformLocation(a2, "u_c");
    dg.bind_vertices(); g.UseProgram(a1); g.Uniform4f(ac, 0.2f, 0.4f, 0.6f, 1); g.UseProgram(a2); g.Uniform4f(bc, 0.2f, 0.4f, 0.6f, 1); g.UseProgram(a1);
    auto go = [&](const Fbo& f) { g.BindFramebuffer(gl::FRAMEBUFFER, f.fbo); g.Clear(gl::COLOR_BUFFER_BIT); };
    auto tri = [&]() { g.DrawArrays(gl::TRIANGLE_STRIP, 0, 4); };
    g.Viewport(0, 0, 80, 72);
    pass("target + clear", 16, [&](int i) { go(half[i & 1]); });
    pass("target + clear + draw", 16, [&](int i) { go(half[i & 1]); tri(); });
    pass("target + draw, no clear", 16, [&](int i) { g.BindFramebuffer(gl::FRAMEBUFFER, half[i & 1].fbo); tri(); });
    if (x.Discard) pass("target + discard + draw, no clear", 16, [&](int i) { const GLenum at = gl::COLOR_ATTACHMENT0; g.BindFramebuffer(gl::FRAMEBUFFER, half[i & 1].fbo); x.Discard(gl::FRAMEBUFFER, 1, &at); tri(); });
    pass("target + clear + 2 draws", 16, [&](int i) { go(half[i & 1]); tri(); tri(); });
    pass("target + clear + 4 draws", 16, [&](int i) { go(half[i & 1]); for (int k = 0; k < 4; ++k) tri(); });
    pass(" .. and a uniform before each of 4", 16, [&](int i) { go(half[i & 1]); for (int k = 0; k < 4; ++k) { g.Uniform4f(ac, (float)k, 0, 0, 1); tri(); } });
    pass(" .. and a viewport before each of 4", 16, [&](int i) { go(half[i & 1]); for (int k = 0; k < 4; ++k) { g.Viewport(k, 0, 70, 72); tri(); } });
    pass(" .. and another program before each of 4", 16, [&](int i) { go(half[i & 1]); for (int k = 0; k < 4; ++k) { g.UseProgram(k & 1 ? a2 : a1); tri(); } });
    pass("target + clear + vertex pointers + draw", 16, [&](int i) { go(half[i & 1]); dg.bind_vertices(); tri(); });
    g.UseProgram(rd); g.Uniform1i(g.GetUniformLocation(rd, "u_t"), 0); g.ActiveTexture(gl::TEXTURE0);
    pass("reads the target drawn before it", 16, [&](int i) { g.BindTexture(gl::TEXTURE_2D, half[(i + 1) & 1].tex); go(half[i & 1]); tri(); });
    pass("one target 16 times, a flush after each", 16, [&](int) { g.BindTexture(gl::TEXTURE_2D, small[0].tex); go(half[0]); tri(); x.Flush(); });
    // ---- uploads: into a texture the pass before has just read, and into the oldest of three
    struct Up { const char* n; int w, h; GLenum f; };
    std::vector<uint8_t> bytes(160 * 144 * 4, 77);
    for (const Up& u : {Up{"L 160x144", 160, 144, gl::LUMINANCE}, Up{"LA 160x144", 160, 144, 0x190A}, Up{"RGBA 160x144", 160, 144, gl::RGBA}, Up{"RGBA 80x72", 80, 72, gl::RGBA}}) {
      GLuint t[3];
      for (GLuint& q : t) q = make_tex(u.w, u.h, gl::NEAREST, u.f);
      for (int n : {1, 3}) {
        pass(std::string("upload ") + u.n + (n == 1 ? ", one texture" : ", three in turn") + ", drawn from", 16, [&](int i) {
          g.BindTexture(gl::TEXTURE_2D, t[i % n]); g.TexSubImage2D(gl::TEXTURE_2D, 0, 0, 0, u.w, u.h, u.f, gl::UNSIGNED_BYTE, bytes.data()); go(half[i & 1]); tri();
        });
      }
    }
    // ---- the five passes' shaders alone
    PassPlan pl;
    { st.level = busy.level; st.plane = busy.plane; pl = plan_passes(st, soft, 0, true); show("five", busy, out[0]); mg.take(); }
    auto alone = [&](const char* n, GLuint p, int w, int h) { const Fbo t[2] = {make_fbo(w, h, gl::NEAREST), make_fbo(w, h, gl::NEAREST)}; mg.take(); g.UseProgram(p); g.Viewport(0, 0, w, h); pass(n, 12, [&](int i) { go(t[i & 1]); tri(); }); };
    alone("five: cells 160x144", mg.p_cells, 160, 144);
    alone("five: one blur 80x72", mg.p_one, 80, 72);
    alone("five: level 2 sideways 40x36", mg.p_wide, 40, 36);
    alone("five: halo 80x72", mg.p_halo, 80, 72);
    mg.take();
    pass("window with halo", 6, [&](int i) { mg.window(0, pl, out[i & 1], r); });
    pass("window with halo, 16-bit window (565)", 6, [&](int i) { mg.window(0, pl, out16[i & 1], r); });
    pass("window without halo", 6, [&](int i) { mg.window(1, pl, out[i & 1], r); });
    pass("window without halo, 16-bit window (565)", 6, [&](int i) { mg.window(1, pl, out16[i & 1], r); });
    { const bool b = dg.has_border_; dg.has_border_ = false; pass("window with halo, no frame round it", 6, [&](int i) { mg.window(0, pl, out[i & 1], r); }); dg.has_border_ = b; }

    // Whole frames. finish = one frame alone, waited for; frame = many in a row, two in flight; calls = time inside them; thread, process = processor time.
    void*(EMBER_GLAPI * Fence)(GLenum, GLuint) = nullptr; GLenum(EMBER_GLAPI * Wait)(void*, GLuint, uint64_t) = nullptr; void(EMBER_GLAPI * Del)(void*) = nullptr;
    if (S(gl::VERSION).find("ES 3") != std::string::npos) {
      Fence = reinterpret_cast<decltype(Fence)>(SDL_GL_GetProcAddress("glFenceSync")); Wait = reinterpret_cast<decltype(Wait)>(SDL_GL_GetProcAddress("glClientWaitSync")); Del = reinterpret_cast<decltype(Del)>(SDL_GL_GetProcAddress("glDeleteSync"));
    }
    const bool fences = Fence && Wait && Del;
    auto whole = [&](const std::string& name, const std::function<void(int)>& f) {
      if (!in_list(only, "frames") || late(name)) return;
      for (int i = 0; i < 4; ++i) f(i);
      x.Finish();
      std::vector<double> fin, call;
      for (int i = 0; i < g_frames / 2; ++i) { const double a = now_ms(); f(i); x.Finish(); fin.push_back(now_ms() - a); }
      void* fence[2] = {nullptr, nullptr};
      double t0 = 0, th = 0, pr = 0;
      for (int i = 0; i < g_frames + 6; ++i) {
        void*& fe = fence[i & 1];
        if (fe) { Wait(fe, 1, 1000000000ull); Del(fe); fe = nullptr; }
        const double a = now_ms();
        if (i == 6) { t0 = a; th = cpu_ms(CLOCK_THREAD_CPUTIME_ID); pr = cpu_ms(CLOCK_PROCESS_CPUTIME_ID); }
        f(i);
        if (fences) fe = Fence(0x9117, 0);
        x.Flush();
        if (i >= 6) call.push_back(now_ms() - a);
      }
      x.Finish();
      const double all = (now_ms() - t0) / g_frames;
      th = (cpu_ms(CLOCK_THREAD_CPUTIME_ID) - th) / g_frames; pr = (cpu_ms(CLOCK_PROCESS_CPUTIME_ID) - pr) / g_frames;
      for (void*& fe : fence) if (fe) { Del(fe); fe = nullptr; }
      const Stat a = stat_of(fin), c = stat_of(call);
      std::printf("FRAME %-34s finish p50=%5.2f p95=%5.2f max=%5.2f  frame=%5.2f  calls mean=%.2f p95=%.2f  cpu thread=%.2f process=%.2f ms%s\n", name.c_str(), a.p50, a.p95, a.max, all, c.mean, c.p95, th, pr, mhz().c_str());
      std::fflush(stdout);
      gl_check(name);
    };
    const char* pick[] = {"blaze_maze_t1500", "mosskeep_t1500", "last_ember_t700", "sunward_title", "updraft_t3000", "ember_pinball_t700", "warmlings_t1500", "glacier_slide_title"};
    for (int n = 0; n < 4; ++n) {
      const Scene& s = find(pick[n]);
      set_look(s.pal, soft);
      whole(std::string(pick[n]) + " today", [&](int i) { show("today", s, out[i & 1]); });
      whole(std::string(pick[n]) + " as built", [&](int i) { show("built", s, out[i & 1]); });
      whole(std::string(pick[n]) + " five passes", [&](int i) { show("five", s, out[i & 1]); });
      whole(std::string(pick[n]) + " five, no upload", [&](int i) { show("fed", s, out[i & 1]); });
      double c = 0; int k = 0;
      for (int cp : {1, 3}) { mg.copies = cp; whole(std::string(pick[n]) + " cpu halo, copies=" + std::to_string(cp), [&](int i) { show("cpu", s, out[i & 1]); c += mg.cpu_ms; ++k; }); }
      if (k) std::printf("HALO %-22s worked out on the CPU in %.3f ms\n", pick[n], c / k);
    }

    // the pictures, and how far apart they are on this GPU
    if (in_list(only, "pictures"))
      for (const char* n : pick) {
        const Scene& s = find(n);
        set_look(s.pal, soft);
        show("today", s, out[0]); const std::vector<uint8_t> a = read_px(out[0]);
        if (!ppm.empty()) write_ppm(ppm + "/" + n + "_today.ppm", a, win_w, win_h);
        for (const char* v : {"built", "five", "cpu"}) {
          show(v, s, out[1]); const std::vector<uint8_t> b = read_px(out[1]);
          Diff D;
          add_diff(D, a, b, win_w, win_h, r);
          std::printf("PICTURE %-22s %-5s against today: largest %d, mean %.3f, pixels off by >1 %.3f%% >2 %.4f%% >4 %.4f%%\n", n, v, D.worst, (D.sum[0] + D.sum[1] + D.sum[2]) / (3.0 * D.n), D.over1 * 100.0 / D.n, D.over2 * 100.0 / D.n, D.over4 * 100.0 / D.n);
          if (!ppm.empty() && std::string(v) == "five") write_ppm(ppm + "/" + n + "_five.ppm", b, win_w, win_h);
        }
        for (int dith = 0; dith < 2; ++dith) {               // the same picture in a 16-bit window, without and with the GPU's dither
          if (dith) x.Enable(gl::DITHER);
          show("five", s, out16[0]); const std::vector<uint8_t> b = read_px(out16[0]);
          g.Disable(gl::DITHER);
          if (!ppm.empty() && (std::string(n) == "mosskeep_t1500" || std::string(n) == "last_ember_t700")) write_ppm(ppm + "/" + n + (dith ? "_565_dither.ppm" : "_565.ppm"), b, win_w, win_h);
        }
      }

    // on the screen itself, with its vsync
    if (window && in_list(only, "screen"))
      for (const char* v : {"today", "built", "five", "cpu"}) {
        if (late(std::string("screen ") + v)) continue;
        SDL_GL_SetSwapInterval(1);
        const Fbo screen = {0, 0, win_w, win_h};
        std::vector<double> iv, call, sw;
        double prev = 0, th = 0, pr = 0;
        for (int i = 0; i < 180; ++i) {
          const Scene& s = find(pick[(i / 23) % 8]);
          if (i % 23 == 0) set_look(s.pal, soft);
          if (i == 21) { th = cpu_ms(CLOCK_THREAD_CPUTIME_ID); pr = cpu_ms(CLOCK_PROCESS_CPUTIME_ID); }
          const double a = now_ms();
          show(v, s, screen);
          const double c = now_ms();
          SDL_GL_SwapWindow(win);
          const double e = now_ms();
          if (i > 20) { iv.push_back(e - prev); call.push_back(c - a); sw.push_back(e - c); }
          prev = e;
        }
        th = (cpu_ms(CLOCK_THREAD_CPUTIME_ID) - th) / 159; pr = (cpu_ms(CLOCK_PROCESS_CPUTIME_ID) - pr) / 159;
        const Stat a = stat_of(iv), c = stat_of(call), w = stat_of(sw);
        std::printf("SCREEN %-6s fps=%.1f interval p50=%.2f p95=%.2f max=%.2f  calls mean=%.2f p95=%.2f  swap mean=%.2f  cpu thread=%.2f process=%.2f ms%s\n", v, 1000 / a.mean, a.p50, a.p95, a.max, c.mean, c.p95, w.mean, th, pr, mhz().c_str());
        std::fflush(stdout);
      }
  }
  old.destroy();
  dg.destroy();
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  std::printf("DONE in %.1f s\n", (now_ms() - start) / 1000);
  return 0;
}
