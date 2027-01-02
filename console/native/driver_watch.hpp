// DriverWatch: a graphics driver that does not come back. While the display's way is still on trial in a start (console/display/display_way.hpp), the thread that draws says when it goes into a step
// of the display's and when it is out of it again: two numbers in memory, no call of the system. A thread of its own looks at them once a second, later once in ten, and when one step
// takes longer than it was given, `act` is called from that thread.
// ProgramRestart: this program again in its own place, for a start that hangs before it showed a picture: the player would otherwise sit before a dark screen with nothing to do but to switch the
// handheld off. Everything it needs is made ready beforehand; go() asks for no memory and no lock that the hung thread may hold.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <condition_variable>
#include <mutex>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

#include "display_way.hpp"

#if !defined(_WIN32)
extern char** environ;
#endif

namespace ember::pocket {

class DriverWatch {
 public:
  using Still = std::function<bool()>;
  // `ms`: what one step may take. act(what, still): `still()` is false as soon as the step is over after all. `back`: called by the thread that draws when a step that was given up comes back.
  DriverWatch(int ms, std::function<void(const char* what, const Still& still)> act, std::function<void()> back)
      : ms_(ms), act_(std::move(act)), back_(std::move(back)) {
#if !defined(_WIN32)
    if (::pipe(end_) != 0) { end_[0] = end_[1] = -1; return; }
    for (int fd : end_) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    thread_ = std::thread([this] { run(); });
  }
  ~DriverWatch() {
#if defined(_WIN32)
    { std::lock_guard<std::mutex> l(m_); done_ = true; }
    cv_.notify_all();
#else
    if (end_[1] >= 0) ::close(end_[1]);
#endif
    if (thread_.joinable()) thread_.join();
#if !defined(_WIN32)
    if (end_[0] >= 0) ::close(end_[0]);
#endif
  }
  DriverWatch(const DriverWatch&) = delete;
  DriverWatch& operator=(const DriverWatch&) = delete;

  // From the thread that draws: a step begins (or the next one, in its place), or nullptr: it is out.
  void step(const char* what) {
    const int64_t t = now();
    if (const int64_t s = since_.load(); s != 0) longest_ = std::max(longest_, t - s);
    since_.store(0);      // (out of the old one first: after this `still()` is false, whatever the watch is about)
    if (acted_.exchange(false)) back_();
    if (!what) return;
    what_.store(what);
    since_.store(t);
  }
  void calm() { calm_.store(true); }          // the way has proved itself: one look in ten seconds is enough from here on
  int64_t longest_ms() const { return longest_; }

 private:
  static int64_t now() { return std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
  bool over(int ms) {   // waits; true: the watch is over. (poll counts on the clock that nobody sets; a wait for a condition does not on every system)
#if defined(_WIN32)
    std::unique_lock<std::mutex> l(m_);
    return cv_.wait_for(l, std::chrono::milliseconds(ms), [this] { return done_; });
#else
    pollfd p = {end_[0], POLLIN, 0};
    return ::poll(&p, 1, ms) > 0;
#endif
  }
  void run() {
    while (!over(calm_.load() ? std::max(ms_ / 2, 10000) : std::clamp(ms_ / 4, 1, 1000))) {
      const int64_t s = since_.load();
      if (s == 0 || s == seen_ || now() - s < ms_) continue;
      seen_ = s;   // (one step is given up once)
      acted_.store(true);
      act_(what_.load(), [this, s] { return since_.load() == s; });
    }
  }
  const int ms_;
  std::function<void(const char*, const Still&)> act_;
  std::function<void()> back_;
  std::atomic<int64_t> since_{0};
  std::atomic<const char*> what_{""};
  std::atomic<bool> acted_{false}, calm_{false};
  int64_t seen_ = 0, longest_ = 0;
#if defined(_WIN32)
  std::mutex m_;
  std::condition_variable cv_;
  bool done_ = false;
#else
  int end_[2] = {-1, -1};   // closed at one end: the watch is over
#endif
  std::thread thread_;
};

// The same program with the same arguments in this process' place, from any thread; nothing of this run is closed or saved (it is for a start that never got as far as a picture). The new one
// finds EMBER_HALO_MOST=<way> and goes no higher, whatever the card says. Where that cannot be done the program ends with the code 86, which at least gives the screen back to whoever
// started it.
class ProgramRestart {
 public:
  ProgramRestart() {
#if defined(__linux__)
    if (std::FILE* f = std::fopen("/proc/self/cmdline", "rb")) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) all_.append(b, n); std::fclose(f); }
    for (size_t i = 0; i < all_.size();) { args_.push_back(&all_[i]); const size_t e = all_.find('\0', i); if (e == std::string::npos) break; i = e + 1; }
    args_.push_back(nullptr);
    for (char** e = environ; e && *e; ++e) if (std::strncmp(*e, kMost, sizeof kMost - 1) != 0) words_.emplace_back(*e);
    for (std::string& w : words_) env_.push_back(&w[0]);
    env_.push_back(most_);
    env_.push_back(nullptr);
#endif
  }
  ProgramRestart(const ProgramRestart&) = delete;
  ProgramRestart& operator=(const ProgramRestart&) = delete;

  [[noreturn]] void go(const char* what, ember::display::Way next) {
    char t[240];
    const int n = std::snprintf(t, sizeof t, "display: the graphics driver hangs in this step: %s. The program starts again and draws another way (%s)\n", what, ember::display::way_name(next));
#if defined(_WIN32)
    if (n > 0) std::fputs(t, stderr);
#else
    if (n > 0) { const ssize_t r = ::write(2, t, std::min(size_t(n), sizeof t - 1)); (void)r; }
#endif
#if defined(__linux__)
    std::snprintf(most_, sizeof most_, "%s%s", kMost, ember::display::way_name(next));
    for (int fd = 3; fd < 1024; ++fd) ::fcntl(fd, F_SETFD, FD_CLOEXEC);   // the display, the pads and the sound of this run are let go
    if (args_.size() > 1) ::execve("/proc/self/exe", args_.data(), env_.data());
#endif
    std::_Exit(86);
  }

 private:
  static constexpr char kMost[] = "EMBER_HALO_MOST=";
  char most_[64] = {};
  std::string all_;
  std::vector<char*> args_, env_;
  std::vector<std::string> words_;
};

}  // namespace ember::pocket
