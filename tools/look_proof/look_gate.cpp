// look_gate: the look gate of the halo on the processor (docs/planning/plan_ARM_SPEED.md, section 7, step 2), for the handheld itself.
//   look_gate --scenes FILE [--size WxH] [--looks crisp,soft,glow] [--ppm DIR] [--only a,b,...] [--limit-max 4] [--limit-mean 0.75]
// Every scene of FILE (look_scenes' format) is drawn with the halo in GPU passes (EMBER_HALO=gpu) and with the halo on the processor, in each look, through
// DisplayGl, and read back. A pixel "glows" when either picture differs from the same picture drawn without any halo (Calm's glow factor 0 leaves it out and
// changes nothing else). For the glowing pixels the largest difference and the mean (all three channels) between the two ways are printed against the limits
// of pocket_display_gl_test (4 of 255, 0.75); the other pixels must differ by at most 2, mean 0.08. A scene named hs_NAME_LOOK_sS (the seven halo scenes of
// the PC test) is drawn in that look and scale only. The last line is "GATE PASS" or "GATE FAIL n". With --ppm the pairs of the worst scenes are written.
// Build: tools/look_proof/CMakeLists.txt (target look_gate). Exit 0 = pass, 1 = fail or no GL.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "display_gl.hpp"

using namespace ember::display;

namespace {
struct Scene { std::string name; int level = 100; bool plane = false; uint8_t pal[64]; std::vector<uint8_t> fb, lp; };

std::vector<Scene> load_scenes(const std::string& path) {
  std::vector<Scene> out;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return out;
  char magic[8];
  uint32_t n = 0;
  if (std::fread(magic, 1, 8, f) == 8 && !std::memcmp(magic, "LOOKSCN1", 8) && std::fread(&n, 4, 1, f) == 1)
    for (uint32_t i = 0; i < n; ++i) {
      Scene s;
      char nm[48];
      uint8_t lv[2];
      s.fb.resize(23040);
      s.lp.resize(23040);
      if (std::fread(nm, 1, 48, f) != 48 || std::fread(lv, 1, 2, f) != 2 || std::fread(s.pal, 1, 64, f) != 64 || std::fread(s.fb.data(), 1, 23040, f) != 23040 ||
          std::fread(s.lp.data(), 1, 23040, f) != 23040)
        break;
      nm[47] = 0;
      s.name = nm;
      s.level = lv[0];
      s.plane = lv[1] != 0;
      out.push_back(s);
    }
  std::fclose(f);
  return out;
}

struct Target {
  unsigned fbo = 0, tex = 0;
  int w = 0, h = 0;
};
gl::Gles2 g;

Target make_target(int w, int h) {
  Target t;
  t.w = w;
  t.h = h;
  g.ActiveTexture(gl::TEXTURE0);
  g.GenTextures(1, &t.tex);
  g.BindTexture(gl::TEXTURE_2D, t.tex);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, (gl::GLint)gl::NEAREST);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, (gl::GLint)gl::NEAREST);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, (gl::GLint)gl::CLAMP_TO_EDGE);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, (gl::GLint)gl::CLAMP_TO_EDGE);
  g.PixelStorei(gl::UNPACK_ALIGNMENT, 1);
  g.TexImage2D(gl::TEXTURE_2D, 0, (gl::GLint)gl::RGBA, w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
  g.GenFramebuffers(1, &t.fbo);
  g.BindFramebuffer(gl::FRAMEBUFFER, t.fbo);
  g.FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, t.tex, 0);
  return t;
}

void write_ppm(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%d %d\n255\n", w, h);
  std::vector<uint8_t> row((size_t)w * 3);
  for (int y = 0; y < h; ++y) {
    for (int i = 0; i < w; ++i) for (int c = 0; c < 3; ++c) row[(size_t)i * 3 + c] = rgba[((size_t)y * w + i) * 4 + c];
    std::fwrite(row.data(), 1, row.size(), f);
  }
  std::fclose(f);
}

bool listed(const std::string& list, const std::string& s) { return list.empty() || ("," + list + ",").find("," + s + ",") != std::string::npos; }

struct Result {
  std::string name, look;
  int s = 3;
  int max_glow = 0, max_plain = 0;
  double mean_glow = 0, mean_plain = 0;
  long n_glow = 0;
  bool ok = true;
  std::vector<uint8_t> a, b;   // kept for the pairs
};
}  // namespace

int main(int argc, char** argv) {
  std::string scenes_f, ppm, only, looks = "crisp,soft,glow";
  int W = 640, H = 480, lim_max = 4;
  double lim_mean = 0.75;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--scenes") scenes_f = next();
    else if (a == "--ppm") ppm = next();
    else if (a == "--only") only = next();
    else if (a == "--looks") looks = next();
    else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &W, &H);
    else if (a == "--limit-max") lim_max = std::atoi(next().c_str());
    else if (a == "--limit-mean") lim_mean = std::atof(next().c_str());
    else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
  }
  std::vector<Scene> scenes = load_scenes(scenes_f);
  if (scenes.empty()) { std::printf("FAIL no scenes in '%s'\n", scenes_f.c_str()); return 1; }
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::printf("FAIL SDL_Init: %s\n", SDL_GetError()); return 1; }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_Window* win = SDL_CreateWindow("look_gate", 0, 0, W, H, SDL_WINDOW_OPENGL);
  if (!win) { std::printf("FAIL window: %s\n", SDL_GetError()); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(win);
  if (!ctx) { std::printf("FAIL context: %s\n", SDL_GetError()); return 1; }
  SDL_GL_MakeCurrent(win, ctx);
  auto get = [](const char* n, void*) -> void* { return SDL_GL_GetProcAddress(n); };
  std::string missing, err;
  if (!g.load(get, nullptr, missing)) { std::printf("FAIL missing GLES2: %s\n", missing.c_str()); return 1; }
  DisplayGl dg;
  if (!dg.init(g, err)) { std::printf("FAIL DisplayGl: %s\n", err.c_str()); return 1; }
  const uint8_t* rs = g.GetString(gl::RENDERER);
  std::printf("INFO renderer=%s highp=%d bloom_ok=%d limits max=%d mean=%.2f\n", rs ? (const char*)rs : "?", dg.info().highp ? 1 : 0, dg.info().bloom_ok ? 1 : 0, lim_max, lim_mean);
  dg.clear_border();

  // one picture at scale s: the way (halo on the processor or in passes), glow = 1, or 0 for no halo at all
  Target tg[8];
  auto render = [&](const Scene& sc, int look, int s, bool cpu, double glow, std::vector<uint8_t>& out) {
    Target& t = tg[s];
    if (!t.fbo) t = make_target(160 * s, 144 * s);
    dg.set_halo_cpu(cpu);
    DrawState st;
    st.level = sc.level;
    st.plane = sc.plane;
    st.s = s;
    st.fx = true;
    st.glow = glow;
    dg.draw(st, sc.fb.data(), sc.plane ? sc.lp.data() : nullptr);
    dg.present(t.fbo, t.w, t.h, 0, 0, t.w, t.h, true);
    (void)look;
    return dg.read_pixels(t.fbo, 0, 0, t.w, t.h, out);
  };

  std::vector<Result> all;
  int fails = 0;
  for (const Scene& sc : scenes) {
    if (!listed(only, sc.name)) continue;
    std::vector<std::pair<std::string, int>> runs;   // look, scale
    if (sc.name.compare(0, 3, "hs_") == 0) {         // hs_<scene>_<look>_s<scale>
      const size_t p = sc.name.rfind("_s");
      const size_t q = sc.name.rfind('_', p - 1);
      runs.push_back({sc.name.substr(q + 1, p - q - 1), std::atoi(sc.name.c_str() + p + 2)});
    } else {
      size_t i = 0;
      while (i <= looks.size()) {
        const size_t e = looks.find(',', i);
        runs.push_back({looks.substr(i, e == std::string::npos ? std::string::npos : e - i), 3});
        if (e == std::string::npos) break;
        i = e + 1;
      }
    }
    for (const auto& r : runs) {
      int look = 0;
      if (!parse_look(r.first, look) || r.second < 1 || r.second > 7) { std::printf("FAIL unknown look or scale %s %d\n", r.first.c_str(), r.second); ++fails; continue; }
      dg.set_palette(sc.pal);
      dg.set_look(preset_for_look(look), 0);
      std::vector<uint8_t> A, B, N;
      if (!render(sc, look, r.second, false, 1.0, A) || !render(sc, look, r.second, true, 1.0, B) || !render(sc, look, r.second, true, 0.0, N)) {
        std::printf("FAIL %s %s: read-back failed\n", sc.name.c_str(), r.first.c_str());
        ++fails;
        continue;
      }
      Result R;
      R.name = sc.name;
      R.look = r.first;
      R.s = r.second;
      double sum_g = 0, sum_p = 0;
      long n_p = 0;
      for (size_t p = 0; p < A.size() / 4; ++p) {
        const bool glow = memcmp(&A[p * 4], &N[p * 4], 3) != 0 || memcmp(&B[p * 4], &N[p * 4], 3) != 0;
        for (int c = 0; c < 3; ++c) {
          const int d = std::abs(int(A[p * 4 + c]) - int(B[p * 4 + c]));
          if (glow) { sum_g += d; ++R.n_glow; R.max_glow = std::max(R.max_glow, d); }
          else { sum_p += d; ++n_p; R.max_plain = std::max(R.max_plain, d); }
        }
      }
      R.mean_glow = R.n_glow ? sum_g / double(R.n_glow) : 0;
      R.mean_plain = n_p ? sum_p / double(n_p) : 0;
      R.ok = R.max_glow <= lim_max && R.mean_glow <= lim_mean && R.max_plain <= 2 && R.mean_plain <= 0.08;
      if (!R.ok) ++fails;
      std::printf("%s %-28s %-6s s=%d glowing %7ld  max %d mean %.4f | plain max %d mean %.4f\n", R.ok ? "ok  " : "FAIL", R.name.c_str(), R.look.c_str(), R.s,
                  R.n_glow / 3, R.max_glow, R.mean_glow, R.max_plain, R.mean_plain);
      std::fflush(stdout);
      if (!ppm.empty() && (!R.ok || sc.name.compare(0, 3, "hs_") == 0)) {
        const std::string base = ppm + "/" + R.name + "_" + R.look;
        write_ppm(base + "_gpu.ppm", A, 160 * R.s, 144 * R.s);
        write_ppm(base + "_cpu.ppm", B, 160 * R.s, 144 * R.s);
      }
      R.a.clear();
      all.push_back(std::move(R));
    }
  }
  int mx = 0;
  double mm = 0, worst_mean = 0;
  std::string worst;
  for (const Result& R : all) {
    mx = std::max(mx, R.max_glow);
    if (R.mean_glow > worst_mean) { worst_mean = R.mean_glow; worst = R.name + "/" + R.look; }
    mm += R.mean_glow;
  }
  std::printf("SUMMARY comparisons=%zu largest glow difference=%d, mean of the means=%.4f, worst mean=%.4f (%s)\n", all.size(), mx, all.empty() ? 0.0 : mm / all.size(), worst_mean, worst.c_str());
  if (fails) std::printf("GATE FAIL %d\n", fails);
  else std::printf("GATE PASS\n");
  dg.destroy();
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return fails ? 1 : 0;
}
