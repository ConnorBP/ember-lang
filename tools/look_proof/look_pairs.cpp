// look_pairs: pictures of the halo drawn two ways, side by side on the handheld itself, for a person to judge (plan_ARM_SPEED.md, step 2, look gate part 2).
//   look_pairs --scenes FILE --list scene:look,scene:look,... [--size WxH] [--key FILE] [--seed N]
// Each pair is the same scene in the same look at 2x, once with the halo in GPU passes and once with the halo on the processor, left and right. Which way is on
// which side is drawn by chance and written to the key file (look_pairs.key), not on the screen: say which side looks better, or that you see no difference,
// and read the key afterwards. Keys: Right / Left (D-pad or arrows) next / previous pair, A or Space swaps the two sides, B or Escape ends.
// Without a display (SDL_VIDEODRIVER=offscreen, --auto) it steps through the list by itself and only writes the key.
#include <SDL.h>

#include <algorithm>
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
}  // namespace

int main(int argc, char** argv) {
  std::string scenes_f, list, key_f = "look_pairs.key";
  int W = 640, H = 480;
  uint32_t seed = 12345;
  bool automatic = false;
  std::string shots;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--scenes") scenes_f = next();
    else if (a == "--list") list = next();
    else if (a == "--key") key_f = next();
    else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &W, &H);
    else if (a == "--seed") seed = (uint32_t)std::atol(next().c_str());
    else if (a == "--auto") automatic = true;
    else if (a == "--shots") shots = next();
    else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
  }
  const std::vector<Scene> scenes = load_scenes(scenes_f);
  std::vector<std::pair<const Scene*, std::string>> pairs;
  for (size_t i = 0; i <= list.size();) {
    const size_t e = list.find(',', i);
    const std::string item = list.substr(i, e == std::string::npos ? std::string::npos : e - i);
    const size_t colon = item.find(':');
    for (const Scene& s : scenes)
      if (s.name == item.substr(0, colon)) pairs.push_back({&s, colon == std::string::npos ? "soft" : item.substr(colon + 1)});
    if (e == std::string::npos) break;
    i = e + 1;
  }
  if (pairs.empty()) { std::printf("FAIL no scene of the list is in '%s'\n", scenes_f.c_str()); return 1; }
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) { std::printf("FAIL SDL_Init: %s\n", SDL_GetError()); return 1; }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_Window* win = SDL_CreateWindow("look_pairs", 0, 0, W, H, SDL_WINDOW_OPENGL | (automatic ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP));
  if (!win) { std::printf("FAIL window: %s\n", SDL_GetError()); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(win);
  if (!ctx) { std::printf("FAIL context: %s\n", SDL_GetError()); return 1; }
  SDL_GL_MakeCurrent(win, ctx);
  SDL_GL_GetDrawableSize(win, &W, &H);
  auto get = [](const char* n, void*) -> void* { return SDL_GL_GetProcAddress(n); };
  gl::Gles2 g;
  std::string missing, err;
  if (!g.load(get, nullptr, missing)) { std::printf("FAIL missing GLES2: %s\n", missing.c_str()); return 1; }
  DisplayGl dg;
  if (!dg.init(g, err)) { std::printf("FAIL DisplayGl: %s\n", err.c_str()); return 1; }
  for (int i = 0; i < SDL_NumJoysticks(); ++i) {   // a pad SDL knows as a game controller, else the raw joystick (the ANS13: A 0, B 1, d-pad 14 up, 15 down, 16 left, 17 right)
    if (SDL_IsGameController(i)) SDL_GameControllerOpen(i);
    else SDL_JoystickOpen(i);
  }

  // the picture is 2x: two of them side by side fit 640 wide; the left one is kept in the border texture (the border shows where the live picture is not)
  const int s = std::max(1, std::min(W / 2 / 160, H / 144));
  const int pw = 160 * s, ph = 144 * s, gap = std::max(0, (W - 2 * pw) / 3), y0 = (H - ph) / 2;
  const int lx = gap, rx = W - gap - pw;
  unsigned fbo = 0, tex = 0;
  g.GenTextures(1, &tex);
  g.BindTexture(gl::TEXTURE_2D, tex);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, (gl::GLint)gl::NEAREST);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, (gl::GLint)gl::NEAREST);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, (gl::GLint)gl::CLAMP_TO_EDGE);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, (gl::GLint)gl::CLAMP_TO_EDGE);
  g.TexImage2D(gl::TEXTURE_2D, 0, (gl::GLint)gl::RGBA, pw, ph, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
  g.GenFramebuffers(1, &fbo);
  g.BindFramebuffer(gl::FRAMEBUFFER, fbo);
  g.FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, tex, 0);

  std::vector<bool> cpu_left(pairs.size());                      // by chance, and the A button swaps it
  for (size_t i = 0; i < pairs.size(); ++i) { seed = seed * 1664525u + 1013904223u; cpu_left[i] = (seed >> 16) & 1; }
  FILE* key = std::fopen(key_f.c_str(), "w");
  if (key) std::fprintf(key, "pair scene look cpu_halo_on_the_left_at_start\n");
  for (size_t i = 0; i < pairs.size() && key; ++i) std::fprintf(key, "%zu %s %s %s\n", i + 1, pairs[i].first->name.c_str(), pairs[i].second.c_str(), cpu_left[i] ? "left" : "right");

  size_t at = 0;
  bool running = true, swapped = false, dirty = true;
  std::vector<uint32_t> border((size_t)W * H);
  std::vector<uint8_t> shot;
  auto show = [&]() {
    const Scene& sc = *pairs[at].first;
    int look = 0;
    parse_look(pairs[at].second, look);
    dg.set_palette(sc.pal);
    dg.set_look(preset_for_look(look), 0);
    DrawState st;
    st.level = sc.level;
    st.plane = sc.plane;
    st.s = s;
    st.fx = true;
    const bool left_cpu = cpu_left[at] != swapped;
    // the left picture into the border image (a bare window of its own size, read back), the right one live
    std::fill(border.begin(), border.end(), 0xFF140E0Bu);     // ABGR of the bare colour (11, 14, 20)
    dg.clear_border();
    dg.set_halo_cpu(left_cpu);
    dg.draw(st, sc.fb.data(), sc.plane ? sc.lp.data() : nullptr);
    dg.present(fbo, pw, ph, 0, 0, pw, ph, true);
    if (dg.read_pixels(fbo, 0, 0, pw, ph, shot))
      for (int y = 0; y < ph; ++y)
        for (int x = 0; x < pw; ++x) {
          const uint8_t* p = &shot[((size_t)y * pw + x) * 4];
          border[(size_t)(y0 + y) * W + lx + x] = 0xFF000000u | (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | p[0];
        }
    // a row of dots at the top: which pair of how many
    for (size_t k = 0; k < pairs.size(); ++k)
      for (int dy = 0; dy < 6; ++dy)
        for (int dx = 0; dx < 6; ++dx) {
          const int x = int(W / 2 - pairs.size() * 8 + k * 16) + dx, y = 10 + dy;
          if (x >= 0 && x < W) border[(size_t)y * W + x] = k == at ? 0xFFE0E0E0u : 0xFF404040u;
        }
    dg.set_border(border.data(), W, H);
    dg.set_halo_cpu(!left_cpu);
    dg.draw(st, sc.fb.data(), sc.plane ? sc.lp.data() : nullptr);
    dg.present(0, W, H, rx, y0, pw, ph, true);
    if (automatic && !shots.empty()) {   // --auto --shots DIR: the window as drawn, a PPM for each pair
      std::vector<uint8_t> w;
      if (dg.read_pixels(0, 0, 0, W, H, w)) {
        FILE* f = std::fopen((shots + "/pair" + std::to_string(at + 1) + ".ppm").c_str(), "wb");
        if (f) {
          std::fprintf(f, "P6\n%d %d\n255\n", W, H);
          for (size_t p = 0; p < (size_t)W * H; ++p) std::fwrite(&w[p * 4], 1, 3, f);
          std::fclose(f);
        }
      }
    }
    SDL_GL_SwapWindow(win);
  };
  while (running) {
    if (dirty) { show(); dirty = false; }
    if (automatic) { if (++at >= pairs.size()) break; dirty = true; continue; }
    SDL_Event ev;
    if (!SDL_WaitEventTimeout(&ev, 500)) continue;
    auto go = [&](int d) { const long n = (long)at + d; if (n >= 0 && n < (long)pairs.size()) { at = (size_t)n; swapped = false; dirty = true; } };
    if (ev.type == SDL_QUIT) running = false;
    else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
      const SDL_Scancode k = ev.key.keysym.scancode;
      if (k == SDL_SCANCODE_RIGHT) go(1);
      else if (k == SDL_SCANCODE_LEFT) go(-1);
      else if (k == SDL_SCANCODE_SPACE) { swapped = !swapped; dirty = true; }
      else if (k == SDL_SCANCODE_ESCAPE) running = false;
    } else if (ev.type == SDL_JOYBUTTONDOWN) {
      switch (ev.jbutton.button) {
        case 17: go(1); break;
        case 16: go(-1); break;
        case 0: swapped = !swapped; dirty = true; break;
        case 1: running = false; break;
        default: break;
      }
    } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
      switch (ev.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: go(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: go(-1); break;
        case SDL_CONTROLLER_BUTTON_A: swapped = !swapped; dirty = true; break;
        case SDL_CONTROLLER_BUTTON_B: running = false; break;
        default: break;
      }
    }
  }
  if (key) std::fclose(key);
  dg.destroy();
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
