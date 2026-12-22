// console/native/pocket_sdl_gl.cpp - see pocket_sdl_gl.hpp.
#include "pocket_sdl_gl.hpp"

namespace ember::pocket {

bool GlPresenter::attempt(const char* title, int x, int y, int w, int h, Uint32 flags, bool full_attrs, std::string& stage,
                          std::string& reason) {
  SDL_GL_ResetAttributes();
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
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
  if (!attempt(title, x, y, w, h, flags, true, stage, reason) && !attempt(title, x, y, w, h, flags, false, stage, reason)) {
    SDL_GL_ResetAttributes();
    return false;
  }
  int r = 0, g = 0, b = 0;
  SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &r);
  SDL_GL_GetAttribute(SDL_GL_GREEN_SIZE, &g);
  SDL_GL_GetAttribute(SDL_GL_BLUE_SIZE, &b);
  rgb[0] = r; rgb[1] = g; rgb[2] = b;
  std::string missing;
  if (!gl.load(&GlPresenter::get_proc, nullptr, missing)) {
    stage = "entry-points";
    reason = "missing " + missing;
    close();
    return false;
  }
  std::string err;
  if (!dg.init(gl, err)) {
    stage = "init";
    reason = err;
    close();
    return false;
  }
  return true;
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
  dg.destroy();
  if (ctx) SDL_GL_DeleteContext(ctx);
  if (win) SDL_DestroyWindow(win);
  ctx = nullptr;
  win = nullptr;
  SDL_GL_ResetAttributes();
}

}  // namespace ember::pocket
