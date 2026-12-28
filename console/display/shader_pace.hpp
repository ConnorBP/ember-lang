// ShaderPace and ShaderGuard: the run time limit of a cart's shaders (docs/planning/plan_GPU_SHADERS.md 10.1, "While running").
// No GL, no clock, no file name of its own: the host tells it how long each picture took (ms, from a fence that was never waited for) and
// reads what to do with the next one. The states:
//   new     this cart's shaders have no record of 60 good pictures here: a marker is written; the host may draw in bands
//   good    60 pictures under 40 ms: marker away, the record is kept (the host stores it)
//   slow    6 in a row over 40 ms: pixels 1 x 2, then 2 x 2, then every other picture; one step back up after 5 s with room
//   bad     one picture over 1 s: 2 x 2 at once; a second time: off for this run
// Room: a step back to finer pixels doubles the work of a picture, so it needs pictures under half of 40 ms. The step from "every other picture" to every picture
// changes nothing about one picture (it is timed whole either way), so 5 s without a slow one are enough: a chip that draws a picture in 30 ms must not stay at half
// the pictures for the rest of the run. A step up that does not hold for as long as it was waited for doubles the wait for the next (up to 8 times), so nothing flaps.
// What the host does itself is not the chip's time and must not come in here: ShaderGl takes builds, ticks, loads and pauses off (pace_void, pace_leave).
//   locked  the marker was still there at the next start (the machine stopped): off for that one run the first time, the second time (or after two
//           lost contexts) off until the key changes
// "off" means gpu() answers 0 and the cart draws its CPU version.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace ember::display {

class ShaderPace {
 public:
  enum State { kNew, kGood, kSlow, kBad, kLocked };
  struct Limits {
    int good_pictures = 60;         // under slow_ms, from the first one, makes a program good
    double slow_ms = 40.0;          // a picture over this is slow
    int slow_run = 6;               // slow pictures in a row that move one step down
    double bad_ms = 1000.0;         // one picture over this is bad
    double recover_ms = 5000.0;     // time at a step, with room (every picture under half of slow_ms), before one step up
    int max_level = 3;              // 0 full, 1 pixels 1 x 2, 2 pixels 2 x 2, 3 pixels 2 x 2 and every other picture
    bool coarse = true;             // false: the host cannot draw coarser pixels (levels 1 and 2 do not exist): a step goes 0 to 3 and 3 to 0
  };
  ShaderPace() = default;
  explicit ShaderPace(const Limits& l) : lim_(l) {}

  // A cart's start. `known_good`: this key has a record of good pictures. `locked`: the quarantine names it.
  void start(bool known_good, bool locked) {
    *this = ShaderPace(lim_);
    state_ = locked ? kLocked : (known_good ? kGood : kNew);
    ever_good_ = known_good;
  }
  // A picture took `ms` of the chip (from its fence), at time `now_ms`.
  void picture(double ms, double now_ms) {
    if (state_ == kLocked || off_) return;
    ++pictures_;
    last_ms_ = ms;
    max_ms_ = std::max(max_ms_, ms);
    const bool slow = ms > lim_.slow_ms, bad = ms > lim_.bad_ms;
    // `since_` is the last moment that was not roomy: a step down, or a picture over the room. A step up needs recover_ms after it.
    const double room = level_ >= 3 ? lim_.slow_ms : lim_.slow_ms * 0.5;
    if (ms > room) since_ = now_ms;
    if (bad) {
      if (bad_seen_) { off_ = true; return; }
      bad_seen_ = true;
      state_ = kBad;
      level_ = std::max(level_, lim_.coarse ? 2 : lim_.max_level);
      run_ = 0;
      return;
    }
    if (slow) {
      if (++run_ >= lim_.slow_run) {
        run_ = 0;
        if (level_ < lim_.max_level) {
          level_ = lim_.coarse ? level_ + 1 : lim_.max_level;
          wait_ = up_at_ >= 0 && now_ms - up_at_ < lim_.recover_ms * wait_ ? std::min(wait_ * 2, 8) : 1;
        }
        if (state_ != kBad) state_ = kSlow;
        good_run_ = 0;
      }
      return;
    }
    run_ = 0;
    if (state_ == kNew && level_ == 0) {
      if (++good_run_ >= lim_.good_pictures) { state_ = kGood; made_good_ = true; ever_good_ = true; }
    }
    if (level_ > 0 && now_ms - since_ >= lim_.recover_ms * wait_) {
      level_ = lim_.coarse ? level_ - 1 : 0;
      since_ = up_at_ = now_ms;
      if (level_ == 0 && (state_ == kSlow || state_ == kBad)) { state_ = ever_good_ ? kGood : kNew; good_run_ = 0; }   // (after a bad one, too: a second bad one still turns the cart off)
    }
  }
  // A lost context. The second one locks the cart's shaders for this key.
  void context_lost() { if (++lost_ >= 2) { state_ = kLocked; } }

  State state() const { return state_; }
  bool off() const { return off_ || state_ == kLocked; }
  int level() const { return level_; }
  int pixel_w() const { return level_ >= 2 ? 2 : 1; }
  int pixel_h() const { return level_ >= 1 ? 2 : 1; }
  // Level 3: every other picture is drawn, the one before is shown again.
  bool skip_picture() { if (level_ < 3) return false; return (skip_flip_ = !skip_flip_); }
  bool bands() const { return state_ == kNew || state_ == kBad; }
  bool needs_marker() const { return state_ == kNew || state_ == kBad || state_ == kSlow; }
  // True once (and cleared) when this start's 60 good pictures were just reached: the host stores the record and takes the marker away.
  bool take_made_good() { const bool r = made_good_; made_good_ = false; return r; }
  int pictures() const { return pictures_; }
  double last_ms() const { return last_ms_; }
  double max_ms() const { return max_ms_; }
  const Limits& limits() const { return lim_; }

 private:
  Limits lim_;
  State state_ = kNew;
  int level_ = 0, run_ = 0, good_run_ = 0, pictures_ = 0, lost_ = 0, wait_ = 1;   // wait_: how many times recover_ms the next step up needs
  double since_ = 0, up_at_ = -1, last_ms_ = 0, max_ms_ = 0;
  bool ever_good_ = false, bad_seen_ = false, off_ = false, made_good_ = false, skip_flip_ = false;
};

// The marker, the record of good keys and the quarantine, as files in one folder (the host gives the saves folder's neighbour).
// shader.booting names the key of the run that has unproven shaders; a start that finds it knows that run stopped the machine (or the
// player cut the power: the cost is one cart drawn without graphics, once per key, not a strike).
class ShaderGuard {
 public:
  void init(const std::string& dir) {
    dir_ = dir;
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    usable_ = !ec;
    stale_ = read_first_line(booting_path());
    once_.clear();
    if (!stale_.empty()) {
      // The first time a key's marker is found, the cart is drawn without its graphics for this one run and tried again at the next start (a player who
      // switched the handheld off while a new cart loaded did nothing wrong, and nothing on the handheld lifts a lock yet). The second time it is locked
      // until the cart, the console or the driver changes.
      if (has_line(strikes_path(), stale_)) add_line(quarantine_path(), stale_);
      else { add_line(strikes_path(), stale_); once_ = stale_; }
      remove_file(booting_path());
    }
  }
  bool locked(const std::string& key) const { return (!once_.empty() && key == once_) || has_line(quarantine_path(), key); }
  bool armed() const { return !armed_.empty(); }
  bool known_good(const std::string& key) const { return has_line(good_path(), key); }
  void arm(const std::string& key) { if (usable_) { std::ofstream o(booting_path(), std::ios::trunc); o << key << "\n"; } armed_ = key; }
  void disarm() { if (!armed_.empty()) remove_file(booting_path()); armed_.clear(); }
  void record_good(const std::string& key) { if (!has_line(good_path(), key)) add_line(good_path(), key); disarm(); }
  void lock(const std::string& key) { if (!has_line(quarantine_path(), key)) add_line(quarantine_path(), key); disarm(); }
  void try_again(const std::string& key) { remove_line(quarantine_path(), key); remove_line(strikes_path(), key); if (once_ == key) once_.clear(); }
  const std::string& stale_key() const { return stale_; }   // the key the previous run left, empty for none
  std::string booting_path() const { return dir_ + "/shader.booting"; }
  std::string quarantine_path() const { return dir_ + "/shader_quarantine.txt"; }
  std::string good_path() const { return dir_ + "/shader_good.txt"; }
  std::string strikes_path() const { return dir_ + "/shader_strikes.txt"; }

 private:
  static void remove_file(const std::string& p) { std::error_code ec; std::filesystem::remove(p, ec); }
  static std::string read_first_line(const std::string& p) { std::ifstream i(p); std::string s; std::getline(i, s); return s; }
  static bool has_line(const std::string& p, const std::string& k) { std::ifstream i(p); std::string s; while (std::getline(i, s)) if (s == k) return true; return false; }
  static void add_line(const std::string& p, const std::string& k) { std::ofstream o(p, std::ios::app); o << k << "\n"; }
  static void remove_line(const std::string& p, const std::string& k) {
    std::vector<std::string> keep;
    { std::ifstream i(p); std::string s; while (std::getline(i, s)) if (s != k) keep.push_back(s); }
    std::ofstream o(p, std::ios::trunc);
    for (const auto& s : keep) o << s << "\n";
  }
  std::string dir_, stale_, armed_, once_;
  bool usable_ = false;
};

}  // namespace ember::display
