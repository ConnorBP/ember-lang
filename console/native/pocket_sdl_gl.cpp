// console/native/pocket_sdl_gl.cpp - see pocket_sdl_gl.hpp.
#include "load_timing.hpp"
#include "pocket_sdl_gl.hpp"
#include "restart_watch.hpp"

#include <cstdlib>
#include <cstring>

namespace ember::pocket {

bool GlPresenter::attempt(const char* title, int x, int y, int w, int h, Uint32 flags, bool full_attrs, int major,
                          std::string& stage, std::string& reason) {
  SDL_GL_ResetAttributes();
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  if (full_attrs) {
    // 8-bit RGB matters: SDL picks the config closest to its 3/3/2 defaults and could take RGB565 where that is offered.
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  }
  // Ask the driver to tell us when it resets the context (glGetGraphicsResetStatus then answers); a driver without it ignores this or refuses the context, and the code below tries again without
  if (notify_) SDL_GL_SetAttribute(SDL_GL_CONTEXT_RESET_NOTIFICATION, SDL_GL_CONTEXT_RESET_LOSE_CONTEXT);
  win = SDL_CreateWindow(title, x, y, w, h, flags | SDL_WINDOW_OPENGL);
  if (!win) {
    stage = "window";
    reason = SDL_GetError();
    return false;
  }
  ctx = SDL_GL_CreateContext(win);
  if (!ctx) {
    stage = "context";
    reason = SDL_GetError();
    SDL_DestroyWindow(win);
    win = nullptr;
    return false;
  }
  if (SDL_GL_MakeCurrent(win, ctx) != 0) {
    stage = "make-current";
    reason = SDL_GetError();
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    ctx = nullptr;
    win = nullptr;
    return false;
  }
  return true;
}

bool GlPresenter::open(const char* title, int x, int y, int w, int h, Uint32 flags, std::string& stage, std::string& reason) {
  // ES 3.0 first: the cart's @shader functions need it, and an ES 3.0 context runs the display's GLSL ES 1.00 programs unchanged.
  // EMBER_GL_ES2=1 asks for 2.0 only. Either way a context that does not come up falls back to the old request.
  const bool es2_only = std::getenv("EMBER_GL_ES2") != nullptr;
  bool made = false;
  for (int round = 0; round < 2 && !made; ++round) {   // the first round asks for reset notifications, the second (a driver that refuses the request) does not
    notify_ = round == 0;
    es_major = 3;
    bool up = !es2_only && (attempt(title, x, y, w, h, flags, true, 3, stage, reason) || attempt(title, x, y, w, h, flags, false, 3, stage, reason));
    if (!up) {
      es_major = 2;
      up = attempt(title, x, y, w, h, flags, true, 2, stage, reason) || attempt(title, x, y, w, h, flags, false, 2, stage, reason);
    }
    made = up;
  }
  if (!made) { SDL_GL_ResetAttributes(); return false; }
  ember::lt_event("gl_context_up");
  if (!bring_up(stage, reason)) { close(); return false; }
  return true;
}

// The context is current: its channel sizes, the entry points, DisplayGl and (ES 3.0) ShaderGl. Shared by open and recover; leaves the window alone.
bool GlPresenter::bring_up(std::string& stage, std::string& reason) {
  int r = 0, g = 0, b = 0;
  SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &r);
  SDL_GL_GetAttribute(SDL_GL_GREEN_SIZE, &g);
  SDL_GL_GetAttribute(SDL_GL_BLUE_SIZE, &b);
  rgb[0] = r; rgb[1] = g; rgb[2] = b;
  std::string missing;
  if (!gl.load(&GlPresenter::get_proc, nullptr, missing)) {
    stage = "entry-points";
    reason = "missing " + missing;
    return false;
  }
  ember::lt_event("gl_entry_points");
  // The saved programs (the display's own, the shader pipeline's): set here, so that a context made again after a loss loads them from their files too.
  if (!program_dir_.empty()) { dg.set_program_cache(program_dir_); sg.preset_program_cache(program_dir_); }
  std::string err;
  if (!dg.init(gl, err)) {
    stage = "init";
    reason = err;
    return false;
  }
  // The halo in one compute dispatch: on the Mali-G31 with its r13p0 driver, where it was measured; any other chip tries it once at its first start and notes the answer beside the
  // saved programs (DisplayGl::choose_halo). EMBER_HALO=compute or =gpu (the passes) says it for any chip; =try asks for the trial.
  {
    const char* env = std::getenv("EMBER_HALO");
    using Way = ember::display::DisplayGl::HaloWay;
    const ember::display::DisplayGl::Info& chip = dg.info();
    if (env && std::strcmp(env, "compute") == 0) dg.set_halo_compute(true);
    else if (ember::display::halo_compute_wanted(env, chip.renderer, chip.version)) dg.choose_halo(Way::Known, program_dir_);
    else if (ember::display::halo_trial_wanted(env, chip.renderer) && (may_try_ || (env && *env))) {
      // (a trial takes two seconds; a driver that is not through after twenty will not be)
      RestartWatch watch(20000, [] { restart_program("the graphics driver hangs in the trial of the halo's dispatch"); });
      dg.choose_halo(Way::Try, program_dir_);
    }
  }
  ember::lt_event("gl_display_init");
  if (es_major >= 3) {
    std::string e2;
    if (!sg.init(gl, e2)) sg_note = e2;
    else if (!std::getenv("EMBER_NO_FUSE")) {   // the fused pass: draws the shader, merges the picture and does the display's first pass in one (plan_GPU_SHADERS 7.3 D)
      if (void* f = get_proc("glDrawBuffers", nullptr)) sg.set_draw_buffers(reinterpret_cast<void (*)(int, const unsigned*)>(f));
      dg.set_p0_hook([this](unsigned lut, double level) { return sg.draw_fused(lut, level); });
    }
  } else {
    sg_note = "the context is OpenGL ES 2.0";
  }
  ember::lt_event("gl_shader_init");
  return true;
}

// A lost context (a GPU reset, a driver that dropped it): every object on it is gone. Drop ours (the driver ignores deletes on a dead context), make a new
// context for the same window with the attributes open() chose, and bring everything up again. On ES 3.0 failing it asks for 2.0 (the CPU's picture then
// goes through the display). False: no context could be made; the window is left for the caller to close.
bool GlPresenter::recover(std::string& stage, std::string& reason) {
  sg.destroy();
  dg.give_up_halo("the context was lost in its first pictures");
  dg.destroy();
  if (ctx) SDL_GL_DeleteContext(ctx);
  ctx = nullptr;
  for (int major : {es_major, 2}) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    if (notify_) SDL_GL_SetAttribute(SDL_GL_CONTEXT_RESET_NOTIFICATION, SDL_GL_CONTEXT_RESET_LOSE_CONTEXT);
    ctx = SDL_GL_CreateContext(win);
    if (!ctx && notify_) { SDL_GL_SetAttribute(SDL_GL_CONTEXT_RESET_NOTIFICATION, SDL_GL_CONTEXT_RESET_NO_NOTIFICATION); ctx = SDL_GL_CreateContext(win); }
    if (!ctx) { stage = "context"; reason = SDL_GetError(); continue; }
    if (SDL_GL_MakeCurrent(win, ctx) != 0) { stage = "make-current"; reason = SDL_GetError(); SDL_GL_DeleteContext(ctx); ctx = nullptr; continue; }
    es_major = major;
    sg_note.clear();
    if (bring_up(stage, reason)) { vsync = SDL_GL_SetSwapInterval(1) == 0; return true; }
    sg.destroy();
    dg.destroy();
    SDL_GL_DeleteContext(ctx);
    ctx = nullptr;
  }
  return false;
}

bool GlPresenter::finish(int s, bool nearest, std::string& stage, std::string& reason) {
  if (!nearest && !dg.ensure_composite(s)) {   // an exact rect is drawn straight into the window
    stage = "composite";
    reason = "no framebuffer of " + std::to_string(160 * s) + "x" + std::to_string(144 * s);
    return false;
  }
  vsync = SDL_GL_SetSwapInterval(1) == 0;
  return true;
}

void GlPresenter::close() {
  if (ctx) {   // GL objects are deleted only while a context exists (after a failed recover() there is none)
    sg.destroy();
    dg.destroy();
    SDL_GL_DeleteContext(ctx);
  }
  if (win) SDL_DestroyWindow(win);
  ctx = nullptr;
  win = nullptr;
  SDL_GL_ResetAttributes();
}

}  // namespace ember::pocket
