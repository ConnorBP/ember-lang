// filter_code_page.cpp - the code page: the filter's own source, coloured, with the knob values beside the @param
// lines, the state of a hot-reloading script (live, error at its line, file gone, file changed), and what a
// programmer wants to know: how long it took to compile and what it costs.
#include "filter_screen_impl.hpp"

#include "aot_info.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <set>

namespace fp {

using namespace ui;
using shell::Canvas;

namespace {

bool isIdent(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

const std::set<std::string>& keywords() {
    static const std::set<std::string> k = {"fn", "let", "const", "return", "if", "else", "while", "for", "in", "struct", "import", "true", "false",
                                            "break", "continue", "match", "mut", "var", "enum", "pub", "extern", "loop", "as", "static", "try", "catch", "throw"};
    return k;
}
const std::set<std::string>& types() {
    static const std::set<std::string> t = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "bool", "string", "void", "usize", "ptr", "str"};
    return t;
}

std::string timeText(long t) {
    if (t <= 0) return "";
    std::time_t tt = t;
    std::tm tmv {};
#if defined(_WIN32)
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    char b[16]; std::snprintf(b, sizeof b, "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    return b;
}

} // namespace

// Colours for one line: keywords orange, types blue, numbers yellow, @ lines red, comments grey, the rest pale.
void FilterScreen::highlight(const std::string& line, std::uint8_t* col) const {
    const std::size_t n = line.size();
    for (std::size_t i = 0; i < n; ++i) col[i] = kSilver;
    std::size_t i = 0;
    // an annotation line
    {
        std::size_t k = 0; while (k < n && line[k] == ' ') ++k;
        if (k < n && line[k] == '@') { for (std::size_t j = k; j < n && !(line[j] == '/' && j + 1 < n && line[j + 1] == '/'); ++j) col[j] = kRed; }
    }
    while (i < n) {
        const char ch = line[i];
        if (ch == '/' && i + 1 < n && line[i + 1] == '/') { for (std::size_t j = i; j < n; ++j) col[j] = kSteel; break; }
        if (ch == '"') {
            std::size_t j = i + 1;
            while (j < n && line[j] != '"') ++j;
            for (std::size_t k = i; k <= j && k < n; ++k) col[k] = kAmber;
            i = j + 1; continue;
        }
        if (std::isdigit(static_cast<unsigned char>(ch)) && (i == 0 || !isIdent(line[i - 1]))) {
            std::size_t j = i;
            while (j < n && (std::isalnum(static_cast<unsigned char>(line[j])) || line[j] == '.')) ++j;
            for (std::size_t k = i; k < j; ++k) col[k] = kGold;
            i = j; continue;
        }
        if (std::isalpha(static_cast<unsigned char>(ch)) || ch == '_') {
            std::size_t j = i;
            while (j < n && isIdent(line[j])) ++j;
            const std::string w = line.substr(i, j - i);
            std::uint8_t c = 255;
            if (keywords().count(w)) c = kOrange;
            else if (types().count(w)) c = kSky;
            if (c != 255) for (std::size_t k = i; k < j; ++k) if (col[k] == kSilver) col[k] = c;
            i = j; continue;
        }
        ++i;
    }
}

int FilterScreen::codeMaxScroll() const { return std::max(0, int(srcLines_.size()) - codeVisibleLines()); }

void FilterScreen::jumpTo(const std::string& needle) {
    for (std::size_t i = 0; i < srcLines_.size(); ++i)
        if (srcLines_[i].find(needle) != std::string::npos) { scroll_ = std::clamp(int(i) - 1, 0, codeMaxScroll()); dirty_ = true; return; }
    toast("NOTHING LIKE THAT IN THIS FILE");
}

void FilterScreen::codeLayoutRefresh() {
    const int pos = filterPos(slot_);
    std::string src;
    hotLine_ = -1;
    if (pos >= kFilterHowl && pos <= kFilterSquelch) {
        const aot::FilterInfo* f = filterInfo(pos);
        src = f && f->source ? std::string(f->source, f->source_size) : std::string();
    } else if (pos == kFilterMyScript) {
        src = (info_.state == ScriptInfo::Error && !info_.errorSource.empty()) ? info_.errorSource : info_.source;
        if (info_.state == ScriptInfo::Error) hotLine_ = info_.errorLine;
        if (src.empty()) src = "// No script yet. Press + NEW, or EDIT A COPY of a built-in filter.\n";
    } else {
        src = "// This slot is empty.\n// Pick a cart, or press + NEW to start a script of your own.\n";
    }
    srcLines_.clear();
    std::size_t a = 0;
    while (a <= src.size()) {
        std::size_t b = src.find('\n', a);
        if (b == std::string::npos) { if (a < src.size()) srcLines_.push_back(src.substr(a)); break; }
        std::string l = src.substr(a, b - a);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        for (auto& ch : l) if (ch == '\t') ch = ' ';
        srcLines_.push_back(std::move(l));
        a = b + 1;
    }
    scroll_ = 0; hscroll_ = 0;
    if (hotLine_ > 0) {                      // show the mistake: the line in the middle, scrolled so its end is in view
        scroll_ = std::clamp(hotLine_ - 8, 0, codeMaxScroll());
        if (hotLine_ <= int(srcLines_.size())) hscroll_ = std::clamp(int(srcLines_[std::size_t(hotLine_ - 1)].size()) - 40, 0, codeMaxHScroll());
    } else if (pos >= kFilterHowl && pos <= kFilterSquelch) jumpTo("@plugin");     // a built-in opens at its knobs, not its helpers
    codeInit_ = true;
}

// The value of the knob a @param line declares, as text (empty when the line is not one or the knob is unknown).
std::string FilterScreen::paramValueText(const std::string& line) {
    const std::size_t at = line.find("@param(");
    if (at == std::string::npos) return {};
    const std::size_t q1 = line.find('"', at);
    if (q1 == std::string::npos) return {};
    const std::size_t q2 = line.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    const std::string name = line.substr(q1 + 1, q2 - q1 - 1);
    const int pos = filterPos(slot_);
    if (pos >= kFilterHowl && pos <= kFilterSquelch) {
        const aot::FilterInfo* f = filterInfo(pos);
        if (!f) return {};
        std::vector<double> sp(kSlotParamCount);
        const std::size_t base = pi(slot_, 0);
        for (std::size_t k = 0; k < kSlotParamCount; ++k) sp[k] = params()[base + k].toPlain(port_.get(base + k));
        float v[32] = {};
        const bool eco = plain(paramIndex(kQuality)) == kQualityEco || (plain(paramIndex(kQuality)) == kQualityAuto && port_.sampleRate() >= 80000.0);
        scriptValues(*f, pos, sp.data(), !(!eco), v);
        for (std::size_t i = 0; i < f->param_count && i < 32; ++i) {
            if (name != f->params[i].name) continue;
            char b[40];
            const std::string u = f->params[i].units;
            if (u == "Hz") { if (v[i] >= 1000) std::snprintf(b, sizeof b, "%.2f kHz", v[i] / 1000.0); else std::snprintf(b, sizeof b, "%.1f Hz", v[i]); }
            else if (u == "dB") std::snprintf(b, sizeof b, "%+.1f dB", v[i]);
            else std::snprintf(b, sizeof b, "%.2f", v[i]);
            return b;
        }
    }
    return {};
}

bool FilterScreen::codeClick(int x, int y, bool) {
    (void)x; (void)y;
    return false;
}

void FilterScreen::drawCode(Canvas& c) {
    ensureLayout();
    const std::uint64_t stamp = port_.scriptStamp(slot_) ^ (std::uint64_t(filterPos(slot_)) << 56) ^ (std::uint64_t(slot_) << 50);
    if (!codeInit_ || stamp != codeStamp_) { codeStamp_ = stamp; info_ = port_.scriptInfo(slot_); codeLayoutRefresh(); }
    const int pos = filterPos(slot_);
    const bool builtin = pos >= kFilterHowl && pos <= kFilterSquelch;
    const bool mine = pos == kFilterMyScript;
    // header strip
    for (std::size_t i = 0; i < ctls_.size(); ++i) {
        const Ctl& k = ctls_[i];
        if (k.kind == Kind::Tab) continue;
        if (k.tag == kJumpKnobs || k.tag == kJumpProcess) {
            const bool hot = int(i) == hover_;
            c.rect(k.r.x, k.r.y, k.r.w, k.r.h, kNight);
            c.frame(k.r.x, k.r.y, k.r.w, k.r.h, hot ? kAmber : kSlate, 1);
            c.text7c(k.r.cx(), k.r.y + 3, k.label, hot ? kCream : kMist);
        }
    }
    for (std::size_t i = 0; i < ctls_.size(); ++i) if (ctls_[i].tag == kSlotA || ctls_[i].tag == kSlotB) drawControl(c, i);
    std::string fname = builtin ? upper(std::string(filterInfo(pos)->name)) + ".EMBER" : mine ? (info_.name.empty() ? "NO SCRIPT YET" : upper(info_.name)) : "EMPTY";
    c.text7(62, 31, fit(fname, 17), builtin ? kAmber : kCream);
    // the state tag at the right
    std::string tag; std::uint8_t tc = kMist;
    if (builtin) { tag = "BUILT IN"; tc = kSteel; }
    else if (mine) switch (info_.state) {
        case ScriptInfo::Live: tag = "LIVE"; tc = kSky; break;
        case ScriptInfo::Error: tag = "ERROR"; tc = kRed; break;
        case ScriptInfo::Missing: tag = "MISSING"; tc = kGold; break;
        case ScriptInfo::Changed: tag = "CHANGED"; tc = kGold; break;
        case ScriptInfo::Blocked: tag = "BLOCKED"; tc = kRed; break;
        case ScriptInfo::Stopped: tag = "STOPPED"; tc = kRed; break;
        default: tag = "NONE"; tc = kSteel; break;
    }
    if (!tag.empty()) {
        const int tw = Canvas::textWidth7(tag);
        c.text7(312 - tw, 31, tag, tc);
        if (mine && info_.state == ScriptInfo::Live) { const int blink = int(now_ * 2) & 1; c.rect(312 - tw - 8, 33, 4, 4, blink ? kSky : kDeep); }
    }
    // the source
    const Rect area = codeArea();
    panel(c, area, kInk, kSlate);
    const int vis = codeVisibleLines();
    const int lineH = 9;
    const int textX = area.x + 30, cols = (area.w - 34 - 6) / 6;
    std::uint8_t col[400];
    for (int i = 0; i < vis; ++i) {
        const int ln = scroll_ + i;
        if (ln >= int(srcLines_.size())) break;
        const std::string& line = srcLines_[std::size_t(ln)];
        const int y = area.y + 3 + i * lineH;
        const bool bad = hotLine_ == ln + 1;
        if (bad) c.rect(area.x + 1, y - 1, area.w - 8, lineH, kWine);
        char num[8]; std::snprintf(num, sizeof num, "%4d", ln + 1);
        c.text7(area.x + 3, y, num, bad ? kRed : kDeep);
        if (bad) c.text7(area.x + 3 + 24, y, "!", kRed);
        const std::size_t n = std::min<std::size_t>(line.size(), 399);
        highlight(line.substr(0, n), col);
        // @param lines carry the knob's value at the end, in a chip over the part that does not fit
        std::string chip = paramValueText(line);
        const int chipCols = chip.empty() ? 0 : int(chip.size()) + 2;
        for (int k = 0; k < cols; ++k) {
            const int ci = hscroll_ + k;
            if (ci >= int(n)) break;
            if (k >= cols - chipCols && chipCols > 0 && int(n) - hscroll_ > cols - chipCols) break;
            const char ch = line[std::size_t(ci)];
            if (ch != ' ') c.text7(textX + k * 6, y, std::string(1, ch), col[ci]);
        }
        if (!chip.empty()) {
            const bool overflow = int(n) - hscroll_ > cols - chipCols;
            const int cx = overflow ? textX + (cols - chipCols) * 6 : textX + (std::max(0, int(n) - hscroll_) + 1) * 6;
            c.rect(cx - 1, y - 1, int(chip.size() + 1) * 6 + 2, lineH, kDeep);
            c.text7(cx + 2, y, "=" + chip, kSky);
        } else if (int(n) - hscroll_ > cols) {
            c.text7(textX + cols * 6, y, ">", kRed);
        }
        if (hotLine_ == ln + 1 && !info_.message.empty()) {
            c.hline(textX, y + 8, std::min<int>(cols, int(n)) * 6, kRed);
        }
    }
    // the scroll bar
    if (int(srcLines_.size()) > vis) {
        const int track = area.h - 6;
        const int th = std::max(8, track * vis / int(srcLines_.size()));
        const int ty = area.y + 3 + (track - th) * scroll_ / std::max(1, codeMaxScroll());
        c.rect(area.x + area.w - 5, area.y + 3, 2, track, kNight);
        c.rect(area.x + area.w - 5, ty, 2, th, kSteel);
    }
    // the status strip
    c.rect(8, 205, 304, 22, kNight);
    std::string l1, l2; std::uint8_t c1 = kSilver, c2 = kMist;
    if (builtin) {
        l1 = "THE REAL FILTER, AS PLAYING. KNOBS = @PARAM LINES"; c1 = kGold;
        l2 = "EDIT A COPY, CHANGE IT, SAVE: YOU HEAR IT LIVE";
    } else if (mine) {
        switch (info_.state) {
        case ScriptInfo::Live:
            l1 = "LIVE: SAVE THE FILE, HEAR IT IN A QUARTER SECOND"; c1 = kSky;
            l2 = "YOUR FILE: " + fitTail(info_.path, 39);
            break;
        case ScriptInfo::Error: {
            l1 = (info_.errorLine > 0 ? "LINE " + std::to_string(info_.errorLine) + ": " : std::string()) + info_.message; c1 = kRed;
            const std::string t = timeText(info_.savedAt);
            l2 = info_.source.empty() ? "NOTHING PLAYING YET: THE SOUND PASSES THROUGH" : "STILL PLAYING THE LAST GOOD VERSION" + (t.empty() ? std::string() : " (" + t + ")");
            break;
        }
        case ScriptInfo::Missing: l1 = "FILE NOT FOUND: THE PROJECT'S COPY IS PLAYING"; c1 = kGold; l2 = "PRESS SAVE A COPY TO PUT IT BACK ON DISK"; break;
        case ScriptInfo::Changed: l1 = "THE FILE CHANGED SINCE THE PROJECT WAS SAVED"; c1 = kGold; l2 = "THE PROJECT'S VERSION IS PLAYING. CHOOSE ONE"; break;
        case ScriptInfo::Blocked: l1 = "THIS HOST DOES NOT ALLOW NEW CODE"; c1 = kRed; l2 = "THE SOUND PASSES THROUGH. THE SCRIPT IS KEPT."; break;
        case ScriptInfo::Stopped: l1 = fit(info_.message, 50); c1 = kRed; l2 = "FIX THE FILE AND SAVE: IT STARTS AGAIN"; break;
        default: l1 = "NO SCRIPT YET"; l2 = "PRESS + NEW, OR EDIT A COPY OF A BUILT-IN"; break;
        }
    } else { l1 = "THIS SLOT IS EMPTY"; l2 = "PICK A CART, OR START A SCRIPT WITH + NEW"; }
    c.text7(12, 208, fit(l1, 50), c1);
    c.text7(12, 217, fit(l2, 50), c2);
    // the programmer's line
    if (mine && info_.version > 0) {
        char b[96];
        std::snprintf(b, sizeof b, "v%llu  compiled in %.0f ms  cost %.0f units/sample", (unsigned long long)info_.version, info_.compileMs, info_.costUnits);
        c.text7(12, 232, fit(b, 50), kSteel);
    } else if (builtin) {
        const aot::FilterInfo* f = filterInfo(pos);
        char b[96];
        std::snprintf(b, sizeof b, "%zu lines, %zu knobs. Compiled into the plugin.", srcLines_.size(), f ? f->param_count : std::size_t(0));
        c.text7(12, 232, fit(b, 50), kSteel);
    }
    for (std::size_t i = 0; i < ctls_.size(); ++i) {
        const Ctl& k = ctls_[i];
        if (k.kind == Kind::Button && k.tag != kSlotA && k.tag != kSlotB) {
            const bool primary = k.tag == kEditCopy || k.tag == kUseFile;
            button(c, k.r, k.label, int(i) == hover_, false, false);
            if (primary) c.frame(k.r.x, k.r.y, k.r.w, k.r.h, int(i) == hover_ ? kCream : kOrange, 1);
        }
    }
}

} // namespace fp
