// DriverWatch: a graphics driver that does not come back. While a way of the display is on trial (console/display/display_way.hpp), the thread that draws says when it goes into a step of the
// display's and when it is out of it again: two numbers in memory, no call of the system. A thread of its own looks at them once a second, later once in two. When one step takes longer than
// any should, `stands` is called from that thread; when it takes longer than it was given, `hung`. The same thread does the writing that nobody need wait for (`idle`, and poke() wakes it).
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
  using Still = std::function<bool()>;   // false as soon as the step is over after all
  struct Acts {
    std::function<void(const Still&)> stands;
    std::function<void(const char* what, const Still&)> hung;
    std::function<void()> back;          // called by the thread that draws, when a step that stood comes back
    std::function<void()> idle;          // at every look when nothing stands still
  };
  static constexpr int kStandsMs = 3000;
  // `ms`: what one step may take; `stands_ms`: after this long the note is to say that it stands.
  DriverWatch(int ms, Acts acts, int stands_ms = kStandsMs) : ms_(ms), stands_ms_(std::min(stands_ms, ms)), acts_(std::move(acts)) {
#if !defined(_WIN32)
    if (::pipe(end_) != 0) { end_[0] = end_[1] = -1; return; }
    for (int fd : end_) { ::fcntl(fd, F_SETFD, FD_CLOEXEC); ::fcntl(fd, F_SETFL, O_NONBLOCK); }
#endif
    thread_ = std::thread([this] { run(); });
  }
  ~DriverWatch() {
    done_.store(true);
    poke();
    if (thread_.joinable()) thread_.join();
#if !defined(_WIN32)
    for (int fd : end_) if (fd >= 0) ::close(fd);
#endif
  }
  bool runs() const { return thread_.joinable(); }
  DriverWatch(const DriverWatch&) = delete;
  DriverWatch& operator=(const DriverWatch&) = delete;

  // From the thread that draws: a step begins (or the next one, in its place), or nullptr: it is out.
  void step(const char* what) {
    const int64_t t = now();
    if (const int64_t s = since_.load(); s != 0) longest_ = std::max(longest_, t - s);
    since_.store(0);      // (out of the old one first: after this `still()` is false, whatever the watch is about)
    if (acted_.exchange(false)) acts_.back();
    if (!what) return;
    what_.store(what);
    since_.store(t);
  }
  void calm() { calm_.store(true); }          // the way has proved itself: one look in two seconds is enough from here on
  void poke() {                               // the thread looks now
#if defined(_WIN32)
    { std::lock_guard<std::mutex> l(m_); poked_ = true; }
    cv_.notify_all();
#else
    const char c = 0;
    if (end_[1] >= 0) { const ssize_t r = ::write(end_[1], &c, 1); (void)r; }
#endif
  }
  int64_t longest_ms() const { return longest_; }

 private:
  static int64_t now() { return std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
  // Never by the clock on the wall, which a handheld sets when its Wi-Fi comes up: poll() counts on the one that nobody sets. (std::condition_variable does not everywhere: with a glibc before 2.30
  // the C++ library turns its waits into pthread_cond_timedwait on the wall's clock, and one that is set back an hour lets it sleep for an hour. It is used on Windows only, which has no poll.)
  void wait(int ms) {
#if defined(_WIN32)
    std::unique_lock<std::mutex> l(m_);
    cv_.wait_for(l, std::chrono::milliseconds(ms), [this] { return poked_; });
    poked_ = false;
#else
    pollfd p = {end_[0], POLLIN, 0};
    char b[64];
    if (::poll(&p, 1, ms) > 0) while (::read(end_[0], b, sizeof b) > 0) {}
#endif
  }
  void run() {
    while (!done_.load()) {
      const int close_by = std::clamp(stands_ms_ / 3, 1, 1000);
      wait(calm_.load() ? 2 * close_by : close_by);
      if (done_.load()) break;
      const int64_t s = since_.load(), took = s ? now() - s : 0;
      const Still still = [this, s] { return since_.load() == s; };
      if (s && took >= stands_ms_ && s != stood_) { stood_ = s; acted_.store(true); acts_.stands(still); }   // (once for each step)
      if (s && took >= ms_ && s != seen_) { seen_ = s; acted_.store(true); acts_.hung(what_.load(), still); }
      if (took < stands_ms_) acts_.idle();
    }
  }
  const int ms_, stands_ms_;
  const Acts acts_;
  std::atomic<int64_t> since_{0};
  std::atomic<const char*> what_{""};
  std::atomic<bool> acted_{false}, calm_{false}, done_{false};
  int64_t seen_ = 0, stood_ = 0, longest_ = 0;
#if defined(_WIN32)
  std::mutex m_;
  std::condition_variable cv_;
  bool poked_ = false;
#else
  int end_[2] = {-1, -1};
#endif
  std::thread thread_;
};

// The same program with the same arguments in this process' place, from any thread; nothing of this run is closed or saved (it is for a start that never got as far as a picture). The new one
// finds EMBER_HALO_MOST=<way>,<failures in a row> and goes no higher, whatever the card says. Where that cannot be done the program ends with the code 86, which at least gives the screen back to whoever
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

  [[noreturn]] void go(const char* what, ember::display::Way next, int fails) {
    char t[240];
    const int n = std::snprintf(t, sizeof t, "display: the graphics driver hangs in this step: %s. The program starts again and draws this way: %s\n", what, ember::display::way_name(next));
#if defined(_WIN32)
    if (n > 0) std::fputs(t, stderr);
#else
    if (n > 0) { const ssize_t r = ::write(2, t, std::min(size_t(n), sizeof t - 1)); (void)r; }
#endif
#if defined(__linux__)
    std::snprintf(most_, sizeof most_, "%s%s,%d", kMost, ember::display::way_name(next), fails);
    for (int fd = 3; fd < 1024; ++fd) ::fcntl(fd, F_SETFD, FD_CLOEXEC);   // the display, the pads and the sound of this run are let go
    if (args_.size() > 1) ::execve("/proc/self/exe", args_.data(), env_.data());
#endif
    (void)fails;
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
