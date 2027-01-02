// RestartWatch: a step that may never come back. While the object lives a thread of its own counts the time; when the step takes longer than it was given, `act` is called from that thread.
// Used for the first try of the halo's dispatch on a chip nobody has tried (pocket_sdl_gl.cpp): a driver that hangs in its compiler would otherwise leave a player before a dark screen with
// nothing to do but to switch the handheld off. restart_program() starts this program again in its own place; the note the trial left on the card (console/display/halo_trial.hpp) and
// EMBER_HALO=gpu both keep the new one from trying again.
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ember::pocket {

class RestartWatch {
 public:
  RestartWatch(int ms, std::function<void()> act)
      : thread_([this, ms, act = std::move(act)] {
          std::unique_lock<std::mutex> l(m_);
          if (!cv_.wait_for(l, std::chrono::milliseconds(ms), [this] { return done_; })) { l.unlock(); act(); }
        }) {}
  ~RestartWatch() {
    { std::lock_guard<std::mutex> l(m_); done_ = true; }
    cv_.notify_all();
    thread_.join();
  }
  RestartWatch(const RestartWatch&) = delete;
  RestartWatch& operator=(const RestartWatch&) = delete;

 private:
  std::mutex m_;
  std::condition_variable cv_;
  bool done_ = false;
  std::thread thread_;   // last: it starts when the others are made
};

// The same program with the same arguments in this process' place, from any thread; nothing of this run is closed or saved (it is for a start that never got as far as a game). Where
// that cannot be done the program ends with the code 86, which at least gives the screen back to whoever started it.
[[noreturn]] inline void restart_program(const char* why) {
  std::fprintf(stderr, "display: %s; the program starts again without it\n", why);
  std::fflush(nullptr);
#if defined(__linux__)
  std::string all;
  if (std::FILE* f = std::fopen("/proc/self/cmdline", "rb")) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) all.append(b, n); std::fclose(f); }
  std::vector<char*> args;
  for (size_t i = 0; i < all.size(); i = all.find('\0', i) + 1) { args.push_back(&all[i]); if (all.find('\0', i) == std::string::npos) break; }
  args.push_back(nullptr);
  setenv("EMBER_HALO", "gpu", 1);
  for (int fd = 3; fd < 1024; ++fd) fcntl(fd, F_SETFD, FD_CLOEXEC);   // the display, the pads and the sound of this run are let go
  if (args.size() > 1) execv("/proc/self/exe", args.data());
#endif
  std::_Exit(86);
}

}  // namespace ember::pocket
