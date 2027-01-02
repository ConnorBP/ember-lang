// HaloTrial: the note on the card about the halo's compute dispatch (DisplayGl::try_halo_compute, docs/planning/plan_DISPLAY.md 19). The dispatch saves a tile chip's driver some
// five milliseconds of the processor for each picture, but a chip it was never tried on may hang in its compiler, draw it wrong or be slower with it. So a chip that is not known is tried once,
// at the program's first start there, and what came out stands in a small file beside the saved programs, one for each driver and text of the programs:
//   no file            never tried: begin() writes "trying" and makes sure that it is on the card, before anything of the dispatch is given to the driver
//   "dispatch"         tried: the same picture, and clearly cheaper, and then the first pictures of the game drawn with it, or the program left in good order
//   anything else      the passes, for as long as the driver and the text stay what they are. "passes" with the reason; "trying" without a result, which is what a start finds after the
//                      driver hung or the program was ended in the middle; a file that cannot be read or that says something unknown
// Where the note cannot be written (a full card, a card that cannot be written) there is no trial: without the note the next start could not know of a hang.
// The result is written over "trying" in the same few bytes, so it needs no more room than the card gave already.
// No GL here. The file is kept by the rules of ProgramCache (never through a link, this user's own).
#pragma once
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "program_cache.hpp"

namespace ember::display {

class HaloTrial : private ProgramCache {
 public:
  enum Answer { kAsk, kDispatch, kPasses };
  static constexpr size_t kBytes = 160;      // the file's length, always
  // What a picture costs one way: from the first call until the chip is through, and how much of it the thread that draws was at work (what the driver takes of the processor: on a tile chip
  // the larger part, and what a game and a battery feel).
  struct Cost { double wall_ms = 0, cpu_ms = 0; };
  // The dispatch is taken only when it is clearly cheaper, both numbers together, and keeps nobody waiting for it. Near to equal the passes stay: they are what every chip was drawn with.
  static constexpr double kCheaper = 0.8, kSlowerMost = 1.25;

  // `dir`: the folder of the saved programs; `driver`: the driver's name and version; `text`: the programs the note is about.
  HaloTrial(const std::string& dir, const std::string& driver, const std::string& text) {
    set_dir(dir);
    const std::string n = name_of(KeyBuilder().add("halo trial").add(driver).add(text).done());
    file_ = dir + "/ht_" + n.substr(3, 32) + ".txt";
  }
  const std::string& file() const { return file_; }
  const std::string& note() const { return note_; }   // what look() read
  std::string why() const { const size_t i = note_.find(' '); return "noted: " + (note_.compare(0, 9, "dispatch ") == 0 || note_.compare(0, 7, "passes ") == 0 ? note_.substr(i + 1) : note_); }   // for the log

  Answer look() {
    note_.clear();
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(file_, ec);
    if (st.type() == std::filesystem::file_type::not_found) return kAsk;
    std::string s;
    if (!read_note(s)) { note_ = "cannot be read"; return kPasses; }
    note_ = s;
    return s == "dispatch" || s.compare(0, 9, "dispatch ") == 0 ? kDispatch : kPasses;
  }

  // Writes "trying" to the card. False: it is not surely there, so nothing may be tried (and what was left of it is taken away again).
  bool begin() {
    std::error_code ec;
    std::filesystem::create_directories(dir(), ec);
    if (!dir_is_ours(true)) return false;
    const std::string b = padded("trying");
    bool ok = false;
    {
      Writer w(file_);
      ok = w.open() && w.write(b.data(), b.size()) && settle(w) && w.close();
      if (!ok) w.abandon();
    }
    std::string s;
    ok = ok && settle_dir() && read_note(s) && s == "trying";
    if (!ok) std::filesystem::remove(file_, ec);
    return ok;
  }

  // The result over "trying". A failure is no error: the next start then finds "trying" and keeps the passes. settled: wait until the card has it (not in a running game: a card may take its
  // time, and what is lost with the current is the good answer, never the warning).
  bool finish(bool dispatch, const std::string& why, bool settled = true) {
    const std::string b = padded(std::string(dispatch ? "dispatch " : "passes ") + why);
#ifdef EMBER_PC_POSIX
    const int fd = ::open(file_.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = ::pwrite(fd, b.data(), b.size(), 0) == (ssize_t)b.size() && (!settled || ::fsync(fd) == 0);
    return ::close(fd) == 0 && ok;
#else
    (void)settled;
    FILE* f = std::fopen(file_.c_str(), "r+b");
    if (!f) return false;
    const bool ok = std::fwrite(b.data(), 1, b.size(), f) == b.size();
    return std::fclose(f) == 0 && ok;
#endif
  }

  static bool cheaper(const Cost& passes, const Cost& dispatch) {
    const double p = passes.wall_ms + passes.cpu_ms, d = dispatch.wall_ms + dispatch.cpu_ms;
    return passes.wall_ms > 0 && dispatch.wall_ms > 0 && d <= p * kCheaper && dispatch.wall_ms <= passes.wall_ms * kSlowerMost;
  }

 private:
  static constexpr const char* kHead = "EMHT0001 ";
  static std::string padded(std::string s) {
    s = kHead + s;
    if (s.size() > kBytes - 1) s.resize(kBytes - 1);
    for (char& c : s) if (c == '\n') c = ' ';
    s.resize(kBytes - 1, ' ');
    return s + "\n";
  }
  bool read_note(std::string& s) const {
    if (!dir_is_ours(false)) return false;
    Reader r(file_, kBytes);
    char b[kBytes];
    if (!r.open() || r.size != kBytes || !r.read(b, kBytes) || b[kBytes - 1] != '\n' || std::memcmp(b, kHead, std::strlen(kHead)) != 0) return false;
    s.assign(b + std::strlen(kHead), b + kBytes - 1);
    s.erase(s.find_last_not_of(' ') + 1);
    return true;
  }
#ifdef EMBER_PC_POSIX
  static bool settle(Writer& w) { return ::fsync(w.fd) == 0; }
  bool settle_dir() const {   // the file's name is in the folder for good, too; a file system that cannot be asked that (EINVAL) is taken as it is
    const int fd = ::open(dir().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0 || errno == EINVAL;
    ::close(fd);
    return ok;
  }
#else
  static bool settle(Writer& w) { return std::fflush(w.f) == 0; }
  bool settle_dir() const { return true; }
#endif
  std::string file_, note_;
};

}  // namespace ember::display
