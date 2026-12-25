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
};

// The last "trap" record of the core's diagnostics (`diag`, len bytes: "kind<TAB>line<TAB>col<TAB>message" per line); a missing
// record gives an empty reason. `stat_line` is the core's own trap line (ec_stat 11), used when the record has none.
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
// Resume, start again, menu. `can_menu` false: no menu choice.
Message pause_message(bool can_menu);

}  // namespace ember::pocket
