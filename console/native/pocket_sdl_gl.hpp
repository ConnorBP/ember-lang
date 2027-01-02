// console/native/pocket_sdl_gl.hpp - the SDL side of the GLES2 screen presenter: window + ES 2.0 context, the entry-point table,
// DisplayGl. SDL is included here and in pocket_sdl*.cpp only; DisplayGl itself (console/display) stays SDL-free.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include <SDL.h>

#include "display_gl.hpp"
#include "driver_watch.hpp"
#include "shader_gl.hpp"

namespace ember::pocket {

class GlPresenter {
 public:
  SDL_Window* win = nullptr;
  SDL_GLContext ctx = nullptr;
  ember::display::gl::Gles2 gl;
  ember::display::DisplayGl dg;
  int rgb[3] = {0, 0, 0};   // the channel sizes the context really has (SDL_GL_GetAttribute)
  ember::display::ShaderGl sg;   // the cart's @shader functions on this context (needs ES 3.0); sg.ready() says whether it came up
  int es_major = 2;          // the context's ES version (3 when the first request worked)
  std::string sg_note;       // why sg is not ready, for the log
  bool vsync = false;       // SDL_GL_SetSwapInterval(1) worked

  // Create the window (flags | SDL_WINDOW_OPENGL) and an OpenGL ES 2.0 context, make it current, load the entry points and
  // initialise DisplayGl. A first try asks for 8-bit RGB without alpha, depth or stencil; if the window or the context fails,
  // one more try asks for the ES 2.0 profile only. On failure stage/reason say where it stopped and nothing is left allocated.
  bool open(const char* title, int x, int y, int w, int h, Uint32 flags, std::string& stage, std::string& reason);
  // When the first layout has to resample the picture (not nearest), its composite at scale s; then the swap interval. False leaves
  // the caller to close().
  bool finish(int s, bool nearest, std::string& stage, std::string& reason);
  // DisplayGl::destroy, SDL_GL_DeleteContext, SDL_DestroyWindow (in that order), then SDL_GL_ResetAttributes.
  void close();
  // A lost context: a new one for the same window, everything on it brought up again (see the .cpp). False: none could be made.
  bool recover(std::string& stage, std::string& reason);
  // before open(): the folder of the saved GPU programs; bring_up (open and recover) hands it to the display and the shader pipeline
  void set_program_dir(const std::string& d) { program_dir_ = d; }
  // before open(): this machine's own number (the card may go to another one: what one of them learned is not the other's), and what is to be done before the program starts again in its own place
  void set_device(const std::string& d) { device_ = d; }
  void set_build(uint32_t b) { build_ = b; }                       // this program's own number (0: none): an update tries again what was lost
  void set_trial(bool asks, bool anew) { asks_ = asks; anew_ = anew; }   // the settings screen's word: the trial is on; a new one, whatever the old one said. (EMBER_HALO wins.)
  void set_before_restart(std::function<void()> f) { before_restart_ = std::move(f); }
  void swap();   // the picture to the screen, and the display is told that it is there
  static void* get_proc(const char* name, void*) { return SDL_GL_GetProcAddress(name); }

 private:
  bool notify_ = true;   // the context was made with reset notifications asked for
  bool bring_up(std::string& stage, std::string& reason);
  void watch();
  static constexpr int kStepMs = 15000;
  bool running_ = false;   // running_: a picture of a game may have been shown (recover): never start again
  std::string device_;
  uint32_t build_ = 0;
  bool asks_ = false, anew_ = false;
  std::function<void()> before_restart_;
  std::unique_ptr<ProgramRestart> restart_;
  std::unique_ptr<DriverWatch> watch_;   // (last: its thread looks at the others)
  std::string program_dir_;   // where the saved GPU programs are (empty: none); applied in bring_up
  bool attempt(const char* title, int x, int y, int w, int h, Uint32 flags, bool full_attrs, int major, std::string& stage, std::string& reason);
};

}  // namespace ember::pocket
