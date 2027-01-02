// console/native/pocket_stop.cpp - see pocket_stop.hpp.
#include "pocket_stop.hpp"

#include <cstdlib>

namespace ember::pocket {

// The line field of a record: "12", or "world.ember:12" when the game is made of several files.
static void read_line(TrapInfo& t, const std::string& field) {
    const size_t c = field.rfind(':');
    const int line = std::atoi(field.c_str() + (c == std::string::npos ? 0 : c + 1));
    if (line <= 0) return;
    t.line = line;
    t.file = c == std::string::npos ? std::string() : field.substr(0, c);
}

// "LINE 12", "LINE 12 OF world.ember", "LINE UNKNOWN", and the part of the game it happened in
static std::string where_words(const TrapInfo& t) {
    std::string w = t.line > 0 ? "LINE " + std::to_string(t.line) : "LINE UNKNOWN";
    if (t.line > 0 && !t.file.empty()) w += " OF " + t.file;
    if (!t.phase.empty()) w += " IN " + (t.phase[0] == '@' ? t.phase.substr(1) : t.phase);   // the font's @ is hard to read
    return w;
}

TrapInfo parse_trap(const char* diag, int len, int stat_line) {
    TrapInfo t;
    t.line = stat_line > 0 ? stat_line : 0;
    if (!diag || len <= 0) return t;
    const std::string d(diag, size_t(len));
    size_t i = 0;
    std::string msg;
    while (i < d.size()) {
        size_t e = d.find('\n', i);
        if (e == std::string::npos) e = d.size();
        const std::string rec = d.substr(i, e - i);
        i = e + 1;
        if (rec.compare(0, 5, "trap\t") != 0) continue;
        const size_t a = rec.find('\t', 5);
        if (a == std::string::npos) continue;
        const size_t b = rec.find('\t', a + 1);
        if (b == std::string::npos) continue;
        read_line(t, rec.substr(5, a - 5));
        msg = rec.substr(b + 1);
    }
    if (msg.empty()) return t;
    // "<phase>: <reason>": the phase is one word that starts with '@'
    if (msg[0] == '@') {
        const size_t c = msg.find(": ");
        if (c != std::string::npos) { t.phase = msg.substr(0, c); msg.erase(0, c + 2); }
    }
    t.reason = msg;
    return t;
}

std::string plain_trap_words(const std::string& reason) {
    auto has = [&](const char* w) { return reason.compare(0, std::char_traits<char>::length(w), w) == 0; };
    if (has("budget exceeded")) return "It got stuck and took far too long.";
    if (has("bounds check") || has("null dereference")) return "It looked for something that is not there.";
    if (has("divide by zero") || has("division overflow") || has("integer overflow")) return "It tried a sum that cannot work.";
    if (has("stack overflow")) return "It kept calling itself and ran out of room.";
    if (has("out of memory")) return "It used up all of its memory.";
    if (has("assertion failed")) return "It found a mistake in itself and stopped.";
    return "It hit a mistake and cannot go on.";
}

Message stop_message(const TrapInfo& t, const StopOptions& o) {
    Message m;
    m.title = "GAME STOPPED";
    m.add(plain_trap_words(t.reason));
    m.add("Saved progress is kept.", Tone::Dim);
    m.add("");
    m.add(where_words(t), Tone::Accent);
    m.add(t.reason.empty() ? std::string("No reason was reported.") : t.reason, Tone::Dim);
    if (o.quick_stops >= 2) {
        m.add("");
        m.add("It stopped again right away. Try another game?");
    }
    m.choices.push_back({"START AGAIN", kMsgAgain});
    m.choices.push_back(o.can_menu ? MessageChoice{"MENU", kMsgMenu} : MessageChoice{"QUIT", kMsgQuit});
    // a game that keeps stopping at once puts the cursor on the way out, so a mashed A cannot loop
    m.first = o.quick_stops >= 2 ? 1 : 0;
    return m;
}

// No trap record: the first error record ("sema<TAB>line<TAB>col<TAB>message") gives the line and the reason.
static void fill_first_error(TrapInfo& t, const char* diag, int len) {
    if (!(t.reason.empty() && diag && len > 0)) return;
    const std::string d(diag, size_t(len));
    size_t i = 0;
    while (i < d.size()) {
        size_t e = d.find('\n', i);
        if (e == std::string::npos) e = d.size();
        const std::string rec = d.substr(i, e - i);
        i = e + 1;
        const size_t a = rec.find('\t');
        if (a == std::string::npos) continue;
        const std::string k = rec.substr(0, a);
        if (k == "warn" || k == "reset" || k == "trap") continue;
        const size_t b = rec.find('\t', a + 1), c = b == std::string::npos ? b : rec.find('\t', b + 1);
        if (c == std::string::npos) continue;
        t.line = 0;
        read_line(t, rec.substr(a + 1, b - a - 1));
        t.reason = k + ": " + rec.substr(c + 1);
        break;
    }
}

Message start_failed_message(const std::string& cart_id, const char* diag, int len) {
    TrapInfo t = parse_trap(diag, len, 0);
    fill_first_error(t, diag, len);
    Message m;
    m.title = "DID NOT START";
    std::string name = cart_id.empty() ? std::string("The game") : cart_id;
    m.add(name + " could not start.");
    const bool in_code = t.phase.empty() && !t.reason.empty();   // a compile or load error, not a trap
    m.add(t.reason.empty() ? std::string("It hit a mistake before it began.")
          : in_code ? std::string("Its code has a mistake that stops it from starting.") : plain_trap_words(t.reason));
    m.add("You are back in the menu.", Tone::Dim);
    m.add("");
    m.add(where_words(t), Tone::Accent);
    m.add(t.reason.empty() ? std::string("No reason was reported.") : t.reason, Tone::Dim);
    m.choices.push_back({"OK", kMsgResume});
    m.cancel_id = kMsgResume;
    return m;
}

Message swap_failed_message(const char* diag, int len) {
    TrapInfo t = parse_trap(diag, len, 0);
    fill_first_error(t, diag, len);
    Message m;
    m.title = "NOT SWAPPED";
    m.add("The new version has a mistake. The old one keeps running.");
    m.add("");
    t.phase.clear();
    m.add(where_words(t), Tone::Accent);
    m.add(t.reason.empty() ? std::string("No reason was reported.") : t.reason, Tone::Dim);
    m.add("");
    m.add("Save the file again when it is fixed.", Tone::Dim);
    m.choices.push_back({"OK", kMsgResume});
    m.cancel_id = kMsgResume;
    return m;
}

Message pause_message(bool can_menu) {
    Message m;
    m.title = "PAUSED";
    m.add("The game waits. Nothing is lost.");
    m.add("SELECT: settings", Tone::Dim);
    m.choices.push_back({"RESUME", kMsgResume});
    m.choices.push_back({"START AGAIN", kMsgAgain});
    if (can_menu) m.choices.push_back({"MENU", kMsgMenu});
    m.cancel_id = kMsgResume;
    return m;
}

void settings_row_text(const SettingsView& v, int i, std::string& label, std::string& value) {
    value.clear();
    switch (i) {
        case kSetVolume: label = "VOLUME"; value = std::to_string(v.volume); break;
        case kSetLook: label = "SCREEN LOOK"; value = v.look; break;
        case kSetBorder: label = "BORDER"; value = v.border; break;
        case kSetCalm: label = "CALM"; value = v.calm ? "on" : "off"; break;
        case kSetSpeed: label = "SHOW SPEED"; value = v.speed ? "on" : "off"; break;
        case kSetGlow:
            label = v.glow_next.empty() ? "GLOW DRAWN IN" : "GLOW NEXT TIME";
            value = v.glow_next == "again" ? "try anew" : v.glow_next == "old" ? "old way" : v.glow_steps < 0 ? "processor" : v.glow_steps == 1 ? "1 step" : v.glow_steps > 1 ? std::to_string(v.glow_steps) + " steps" : "none";
            break;
        default: label = "BACK"; break;
    }
    for (char& c : value) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
}

Message settings_message(const SettingsView& v) {
    Message m;
    m.title = "SETTINGS";
    m.adjustable = true;
    m.add("LEFT RIGHT: change   B: back", Tone::Dim);
    for (int i = 0; i < kSetRows; ++i) {
        MessageChoice c;
        settings_row_text(v, i, c.label, c.value);
        c.id = kSetRowBase + i;
        m.choices.push_back(c);
    }
    m.cancel_id = kSetRowBase + kSetBack;
    return m;
}

}  // namespace ember::pocket
