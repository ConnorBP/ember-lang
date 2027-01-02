// fault_egl: a graphics driver with faults on demand, for tests of the REAL program (console/linux/test_halo_trial.sh). A library that stands where SDL looks for libEGL (SDL_VIDEO_EGL_DRIVER): it
// is linked against the real one, so every call goes there, but the functions the program asks eglGetProcAddress for come back wrapped. Nothing of this is in the program.
//   FAULT_HANG, FAULT_CRASH   a thing of the driver at which it never comes back / dies: "build dispatch", "build down", "draw win", "draw blur", "dispatch", "swap", ... (a program is known by
//                             its text: console/display/display_glsl.inc, display_seven.inc)
//   FAULT_NTH                 the how manieth time (1); FAULT_CONTEXT: only from the how manieth context on (1: the first). FAULT_ONCE=FILE: once in all, the file remembers it
//   FAULT_REFUSE              a program that is not built
//   FAULT_VERSION, FAULT_RENDERER   what the driver calls itself
//   FAULT_SYNC_MS             (with this library in LD_PRELOAD, too) what each fsync of the card takes longer
// On standard error: FAULT <what happened>.
#include <dlfcn.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include "display_core.hpp"
#include "display_seven.inc"

namespace {
const char* env(const char* n) { const char* e = std::getenv(n); return e ? e : ""; }
struct State { std::map<unsigned, std::string> shader, program; unsigned used = 0; int contexts = 0; long met = 0; };
State& st() { static State s; return s; }

void thing(const std::string& t) {
  const bool hang = t == env("FAULT_HANG"), crash = t == env("FAULT_CRASH");
  if (!hang && !crash) return;
  const int from = std::atoi(env("FAULT_CONTEXT"));
  const long nth = std::atol(env("FAULT_NTH"));
  if (st().contexts < from || ++st().met < (nth > 0 ? nth : 1)) return;
  if (const char* once = env("FAULT_ONCE"); *once) {
    if (::access(once, F_OK) == 0) return;
    if (std::FILE* f = std::fopen(once, "w")) std::fclose(f);
  }
  std::fprintf(stderr, "FAULT %s at %s\n", hang ? "hang" : "crash", t.c_str());
  std::fflush(stderr);
  if (crash) ::raise(SIGSEGV);
  for (;;) ::pause();
}

std::string role(const std::string& t) {
  namespace G = ember::display::glsl;
  namespace O = ember::display::glsl_seven;
  if (t.find("local_size_x = 80") != std::string::npos) return "dispatch";
  const std::pair<const char*, const char*> v[] = {{O::kFS_CELLS, "cells"}, {O::kFS_EMIT, "emission"}, {O::kFS_BLUR, "blur"}, {O::kFS_HALO, "halo"}, {G::kFS_FIRST, "first"},
                                                   {G::kFS_ACROSS, "across"}, {G::kFS_DOWN, "down"}, {G::kFS_WIN, "win"}, {G::kFS_FLAT, "flat"}};
  for (const auto& p : v) if (t == p.first) return p.second;
  return std::string();
}

using Fn = void (*)();
Fn real(const char* name) {
  static Fn (*get)(const char*) = reinterpret_cast<Fn (*)(const char*)>(::dlsym(RTLD_NEXT, "eglGetProcAddress"));
  return get ? get(name) : nullptr;
}
template <class F> F real_as(const char* name) { return reinterpret_cast<F>(real(name)); }

void ShaderSource(unsigned s, int n, const char* const* p, const int* l) {
  std::string t;
  for (int i = 0; i < n; ++i) t.append(p[i], l && l[i] >= 0 ? size_t(l[i]) : std::strlen(p[i]));
  st().shader[s] = role(t);
  real_as<decltype(&ShaderSource)>("glShaderSource")(s, n, p, l);
}
void CompileShader(unsigned s) { if (!st().shader[s].empty()) thing("build " + st().shader[s]); real_as<decltype(&CompileShader)>("glCompileShader")(s); }
void GetShaderiv(unsigned s, unsigned what, int* v) {
  real_as<decltype(&GetShaderiv)>("glGetShaderiv")(s, what, v);
  if (what == 0x8B81 && !st().shader[s].empty() && st().shader[s] == env("FAULT_REFUSE")) { *v = 0; std::fprintf(stderr, "FAULT refuses %s\n", st().shader[s].c_str()); }
}
void AttachShader(unsigned p, unsigned s) { if (!st().shader[s].empty()) st().program[p] = st().shader[s]; real_as<decltype(&AttachShader)>("glAttachShader")(p, s); }
void UseProgram(unsigned p) { st().used = p; real_as<decltype(&UseProgram)>("glUseProgram")(p); }
void DrawArrays(unsigned m, int a, int n) { thing("draw " + st().program[st().used]); real_as<decltype(&DrawArrays)>("glDrawArrays")(m, a, n); }
void DispatchCompute(unsigned x, unsigned y, unsigned z) { thing("dispatch"); real_as<decltype(&DispatchCompute)>("glDispatchCompute")(x, y, z); }
const unsigned char* GetString(unsigned n) {
  const char* e = n == 0x1F02 ? env("FAULT_VERSION") : n == 0x1F01 ? env("FAULT_RENDERER") : "";
  return *e ? reinterpret_cast<const unsigned char*>(e) : real_as<decltype(&GetString)>("glGetString")(n);
}
// A saved program would hide whose program it is: none fits here, and each is built from its text.
void ProgramBinary(unsigned, unsigned, const void*, int) {}
}  // namespace

extern "C" {
__attribute__((visibility("default"))) Fn eglGetProcAddress(const char* name) {
  const std::pair<const char*, Fn> ours[] = {{"glShaderSource", reinterpret_cast<Fn>(&ShaderSource)}, {"glCompileShader", reinterpret_cast<Fn>(&CompileShader)}, {"glGetShaderiv", reinterpret_cast<Fn>(&GetShaderiv)},
                                             {"glAttachShader", reinterpret_cast<Fn>(&AttachShader)}, {"glUseProgram", reinterpret_cast<Fn>(&UseProgram)}, {"glDrawArrays", reinterpret_cast<Fn>(&DrawArrays)},
                                             {"glDispatchCompute", reinterpret_cast<Fn>(&DispatchCompute)}, {"glGetString", reinterpret_cast<Fn>(&GetString)}, {"glProgramBinary", reinterpret_cast<Fn>(&ProgramBinary)}};
  for (const auto& p : ours) if (std::strcmp(name, p.first) == 0) return p.second;
  return real(name);
}
__attribute__((visibility("default"))) void* eglCreateContext(void* dpy, void* config, void* share, const int* attribs) {
  void* c = reinterpret_cast<void* (*)(void*, void*, void*, const int*)>(::dlsym(RTLD_NEXT, "eglCreateContext"))(dpy, config, share, attribs);
  if (c) { ++st().contexts; st().shader.clear(); st().program.clear(); }
  return c;
}
__attribute__((visibility("default"))) unsigned eglSwapBuffers(void* dpy, void* surface) {
  thing("swap");
  return reinterpret_cast<unsigned (*)(void*, void*)>(::dlsym(RTLD_NEXT, "eglSwapBuffers"))(dpy, surface);
}
// (only where this library is in LD_PRELOAD: a card that takes its time)
__attribute__((visibility("default"))) int fsync(int fd) {
  const long ms = std::atol(env("FAULT_SYNC_MS"));
  if (ms > 0) { timespec t = {ms / 1000, (ms % 1000) * 1000000}; while (::nanosleep(&t, &t) != 0) {} }
  return reinterpret_cast<int (*)(int)>(::dlsym(RTLD_NEXT, "fsync"))(fd);
}
}
