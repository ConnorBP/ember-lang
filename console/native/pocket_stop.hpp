// console/native/pocket_stop.hpp - the texts of the program's own message screens (SDL-free, game-free): the stop screen (a game
// trapped), the pause screen, and the plain words for what the language reports. They build a Message for pocket_message.hpp.
#pragma once

#include <string>

#include "pocket_message.hpp"

namespace ember::pocket {

struct TrapInfo {
    std::string phase;     // "@on_tick", "@entry", "@on_reload" ("" when the report has none)
    std::string reason;    // what the language says, after the phase: "bounds check: index 12 of 10"
    int line = 0;          // the game's line (0: not known)
    std::string file{};    // the file it is in, for a game made of several ("" otherwise)
};

// The last "trap" record of the core's diagnostics (`diag`, len bytes: "kind<TAB>line<TAB>col<TAB>message" per line); a missing
// record gives an empty reason. A line may have its file before it ("world.ember:12", lines::in_files of cart_lines.hpp). `stat_line` is the core's own trap line (ec_stat 11), used when the record has none.
TrapInfo parse_trap(const char* diag, int len, int stat_line);

// What a player without programming knowledge can read: the first line of the stop screen, from the language's reason.
std::string plain_trap_words(const std::string& reason);

struct StopOptions {
    bool can_menu = true;        // false in the launcher itself: it offers "QUIT" instead of "MENU"
    int quick_stops = 0;         // how many times in a row the game stopped within a few seconds of starting
};
Message stop_message(const TrapInfo& t, const StopOptions& o);
// A game that did not start (a trap in @entry, a compile or load error): `diag` is the core's report (the trap record if there is one, else
// the first error record). The launcher is already running; the message has one choice, OK.
Message start_failed_message(const std::string& cart_id, const char* diag, int len);
// --watch: a changed game file that did not swap in (it does not compile, or its @on_reload failed): the line and the reason; the old game goes on after OK.
Message swap_failed_message(const char* diag, int len);
// Resume, start again, menu. `can_menu` false: no menu choice.
Message pause_message(bool can_menu);

// The settings screen (opened from the pause screen with SELECT): one row per choice, Left and Right change it, A changes it too, B and BACK return.
// Row i has the id kSetRowBase + i; the rows' texts come from the values in `v` (what the rows show right now).
constexpr int kSetVolume = 0, kSetLook = 1, kSetBorder = 2, kSetCalm = 3, kSetSpeed = 4, kSetGlow = 5, kSetBack = 6, kSetRows = 7;
constexpr int kSetRowBase = kMsgUserBase + 40;
struct SettingsView {
    int volume = 7;                  // 0..10
    std::string look = "soft";       // off crisp soft glow
    std::string border = "full";     // handheld full
    bool calm = false;
    bool speed = false;
    int glow_steps = 0;              // how many steps the chip takes for the glow in this start: 1, 3, 7; 0: none of its own (the flat picture); -1: the processor works it out (EMBER_HALO=cpu)
    std::string glow_next;           // what the player asked for the next start: "" (as it is), "again" (a new trial), "old" (back to the way of an untried driver)
};
// The text of row `i` (label, value) for the view: the screen is built from it, and set_row() redraws one row with it.
void settings_row_text(const SettingsView& v, int i, std::string& label, std::string& value);
Message settings_message(const SettingsView& v);

}  // namespace ember::pocket
