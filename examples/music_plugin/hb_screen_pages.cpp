// hb_screen_pages.cpp - the PATTERN and TUNE pages of Hearthbox's window. PATTERN draws two bars of the tune at a time and edits the
// rows of the text with the Music tool's rules (hb_edit); TUNE is the text itself, with a caret that types over the fixed-width rows.
#include "hb_screen_impl.hpp"

#include <algorithm>
#include <cmath>

namespace hb {

using namespace shell;
using ui::Rect;

namespace {
constexpr int kGx = 46, kCw = 8, kViewSteps = 32;
constexpr int kLeadY = 50, kLeadRow = 5, kLeadRows = 15;
constexpr int kBassY = 130, kBassH = 14;
constexpr int kArpY = 148, kArpH = 10;
constexpr int kDrumY = 162, kDrumH = 8;
constexpr int kChordY = 190, kChordH = 14;
const char* const kRoman[7] = {"I", "II", "III", "IV", "V", "VI", "VII"};
const char* const kDegNames = "0123456789abcde";

struct LeadNote { int start, len, deg; bool slideOut; };

std::vector<LeadNote> leadNotes(const std::string& row, int steps) {
    std::vector<LeadNote> out;
    auto at = [&](int s) { const int i = rowIndex(s); return i < int(row.size()) ? row[std::size_t(i)] : '.'; };
    for (int s = 0; s < steps; ++s) {
        const char ch = at(s);
        if (!isDegree(ch)) continue;
        int e = s + 1;
        bool slide = false;
        while (e < steps) {
            const char n = at(e);
            if (n == '.') { ++e; continue; }
            if (n == '~') { slide = true; ++e; break; }   // the slur step belongs to the note that leaves
            break;
        }
        // a '~' may also sit just before the next note after holds
        out.push_back({s, e - s, degreeOf(ch), slide});
    }
    // a slide is '~' on the last step before the next note
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int last = out[i].start + out[i].len - 1;
        out[i].slideOut = at(last) == '~' && i + 1 < out.size();
    }
    return out;
}
}

bool HbScreen::patternCell(int x, int y, Lane& lane, int& step, int& degree) const {
    const int s0 = patBar_ * 16;
    const int steps = int(rows_.chords.size()) * 16;
    if (x < kGx || x >= kGx + kViewSteps * kCw) return false;
    const int s = s0 + (x - kGx) / kCw;
    degree = 0;
    if (y >= kLeadY && y < kLeadY + kLeadRows * kLeadRow) { lane = Lane::Lead; degree = 14 - (y - kLeadY) / kLeadRow; }
    else if (y >= kBassY && y < kBassY + kBassH) lane = Lane::Bass;
    else if (y >= kArpY && y < kArpY + kArpH) lane = Lane::Arp;
    else if (y >= kDrumY && y < kDrumY + 3 * kDrumH) { lane = Lane::Drums; degree = y < kDrumY + kDrumH ? 1 : y < kDrumY + 2 * kDrumH ? 2 : 4; }
    else if (y >= kChordY && y < kChordY + kChordH) { lane = Lane::Chords; step = s / 16; return step < int(rows_.chords.size()); }
    else return false;
    step = s;
    return s < steps;
}

void HbScreen::drawPattern(Canvas& c) {
    const int bars = int(rows_.chords.size());
    const int steps = bars * 16;
    if (patBar_ >= bars) patBar_ = 0;
    const int s0 = patBar_ * 16;
    // header
    c.text7(8, 32, "MAIN", kAmber);
    c.text7(44, 32, "BARS " + std::to_string(patBar_ + 1) + "-" + std::to_string(std::min(bars, patBar_ + 2)) + " OF " + std::to_string(bars), kMist);
    pButton(c, {112, 29, 14, 12}, "<", tBarsPrev, "THE BARS BEFORE", false, 0, 0, patBar_ == 0);
    pButton(c, {128, 29, 14, 12}, ">", tBarsNext, "THE NEXT BARS", false, 0, 0, patBar_ + 2 >= bars);
    {
        static const char* const tn[3] = {"NOTE", "SLIDE", "ERASE"};
        static const char* const th[3] = {"CLICK TO PUT A NOTE. DRAG TO HOLD IT", "CLICK A NOTE TO SLIDE INTO IT FROM THE ONE BEFORE", "CLICK A NOTE TO REMOVE IT"};
        for (int i = 0; i < 3; ++i) pButton(c, {196 + i * 40, 29, 38, 12}, tn[i], tTool, th[i], tool_ == i, i);
        if (rows_.chords.empty()) return;
    }
    const std::string leadRow = rowOf(text_, Lane::Lead), bassRow = rowOf(text_, Lane::Bass), arpRow = rowOf(text_, Lane::Arp), drumRow = rowOf(text_, Lane::Drums);
    const int x1 = kGx + kViewSteps * kCw;
    auto cellX = [&](int s) { return kGx + (s - s0) * kCw; };
    auto at = [&](const std::string& row, int s) { const int i = rowIndex(s); return i < int(row.size()) ? row[std::size_t(i)] : '.'; };
    // labels
    c.text7(8, kLeadY + 28, "LEAD", kGold);
    c.text7(8, kBassY + 4, "BASS", kOrange);
    c.text7(8, kArpY + 2, "ARP", kSky);
    c.text7(8, kDrumY + 1, "KICK", kRed);
    c.text7(8, kDrumY + 9, "SNARE", kCream);
    c.text7(8, kDrumY + 17, "HAT", kSteel);
    c.text7(8, kChordY + 4, "CHORD", kSilver);
    // backgrounds and the beat grid
    c.rect(kGx, kLeadY, kViewSteps * kCw, kLeadRows * kLeadRow, kInk);
    for (int d = 0; d < kLeadRows; ++d) if (d % 7 == 0) c.rect(kGx, kLeadY + (14 - d) * kLeadRow, kViewSteps * kCw, kLeadRow, kNight);
    c.text7(kGx - 10, kLeadY + (14 - 0) * kLeadRow - 1, "0", kSteel);
    c.text7(kGx - 10, kLeadY + (14 - 7) * kLeadRow - 1, "7", kSteel);
    c.text7(kGx - 10, kLeadY + (14 - 14) * kLeadRow - 1, "E", kSteel);
    c.rect(kGx, kBassY, kViewSteps * kCw, kBassH, kInk);
    c.rect(kGx, kArpY, kViewSteps * kCw, kArpH, kInk);
    c.rect(kGx, kDrumY, kViewSteps * kCw, 3 * kDrumH, kInk);
    c.rect(kGx, kChordY, kViewSteps * kCw, kChordH, kInk);
    for (int s = 0; s <= kViewSteps; s += 4) {
        const std::uint8_t col = s % 16 == 0 ? kSlate : kDeep;
        c.vline(kGx + s * kCw, kLeadY, kChordY + kChordH - kLeadY, col);
    }
    // the lead: notes as bars, slides as slanted lines
    {
        const auto notes = leadNotes(leadRow, steps);
        for (std::size_t i = 0; i < notes.size(); ++i) {
            const LeadNote& n = notes[i];
            if (n.start + n.len <= s0 || n.start >= s0 + kViewSteps) continue;
            const int xa = std::max(kGx, cellX(n.start)), xb = std::min(x1, cellX(n.start + n.len));
            const int y = kLeadY + (14 - n.deg) * kLeadRow;
            c.rect(xa, y, std::max(1, xb - xa - 1), kLeadRow - 1, kGold);
            if (n.start >= s0) c.rect(xa, y, 2, kLeadRow - 1, kCream);
            if (n.slideOut) {
                const LeadNote& m = notes[i + 1];
                const int ya = y + kLeadRow / 2, yb = kLeadY + (14 - m.deg) * kLeadRow + kLeadRow / 2;
                c.line(std::min(x1 - 1, cellX(n.start + n.len) - 1), ya, std::min(x1 - 1, cellX(m.start)), yb, kOrange);
            }
        }
    }
    // the bass: r t f o
    for (int s = s0; s < s0 + kViewSteps && s < steps; ++s) {
        const char ch = at(bassRow, s);
        if (ch != 'r' && ch != 't' && ch != 'f' && ch != 'o') continue;
        int e = s + 1;
        while (e < steps && at(bassRow, e) == '.') ++e;
        const int xa = cellX(s), xb = std::min(x1, cellX(e));
        c.rect(xa, kBassY + 1, std::max(1, xb - xa - 1), kBassH - 2, kBlood);
        c.frame(xa, kBassY + 1, std::max(1, xb - xa - 1), kBassH - 2, kOrange, 1);
        c.text7(xa + 2, kBassY + 4, std::string(1, char(ch - 32)), kCream);
    }
    // the arpeggio: on from a digit to a '-'
    {
        int on = 0;
        for (int s = 0; s < s0 && s < steps; ++s) { const char ch = at(arpRow, s); if (ch >= '2' && ch <= '4') on = ch - '0'; else if (ch == '-') on = 0; }
        for (int s = s0; s < s0 + kViewSteps && s < steps; ++s) {
            const char ch = at(arpRow, s);
            if (ch >= '2' && ch <= '4') on = ch - '0'; else if (ch == '-') on = 0;
            if (on) { c.rect(cellX(s), kArpY + 4, kCw - 1, 2, kSky); if (ch >= '2' && ch <= '4') c.text7(cellX(s) + 1, kArpY + 2, std::string(1, ch), kInk); }
        }
    }
    // the drums
    for (int s = s0; s < s0 + kViewSteps && s < steps; ++s) {
        const char ch = at(drumRow, s);
        if (ch < '1' || ch > '7') continue;
        const int v = ch - '0';
        const int x = cellX(s);
        if (v & 1) c.rect(x + 1, kDrumY + 1, kCw - 2, kDrumH - 2, kRed);
        if (v & 2) c.rect(x + 1, kDrumY + kDrumH + 1, kCw - 2, kDrumH - 2, kCream);
        if (v & 4) c.rect(x + 1, kDrumY + 2 * kDrumH + 1, kCw - 2, kDrumH - 2, kSteel);
    }
    // the chords: one a bar
    for (int b = patBar_; b < patBar_ + 2 && b < bars; ++b) {
        const int d = rows_.chords[std::size_t(b)] - '0';
        const int x = kGx + (b - patBar_) * 16 * kCw;
        c.rect(x + 1, kChordY + 1, 16 * kCw - 2, kChordH - 2, kNight);
        c.frame(x + 1, kChordY + 1, 16 * kCw - 2, kChordH - 2, kSlate, 1);
        c.text7(x + 6, kChordY + 4, std::to_string(d) + "  " + (d >= 0 && d < 7 ? kRoman[d] : "?"), kCream);
    }
    // the playing step
    if (playStep_ >= 0 && now_ - playSeenAt_ < 1.5 && playSection_ == 0 && playStep_ >= s0 && playStep_ < s0 + kViewSteps) {
        const int x = cellX(playStep_);
        c.rect(x, kLeadY, kCw, kChordY + kChordH - kLeadY, kAmber);
        // redraw nothing: the bar is a thin frame
        c.rect(x + 1, kLeadY, kCw - 2, kChordY + kChordH - kLeadY, kInk);
        c.vline(x, kLeadY, kChordY + kChordH - kLeadY, kAmber);
        c.vline(x + kCw - 1, kLeadY, kChordY + kChordH - kLeadY, kAmber);
    }
    // the cell under the pointer
    Lane lane; int step = 0, deg = 0;
    std::string info = "CLICK THE GRID. RIGHT CLICK ERASES";
    if (mouseIn_ && patternCell(mx_, my_, lane, step, deg)) {
        const int bar = step / 16 + (lane == Lane::Chords ? 0 : 0);
        if (lane == Lane::Chords) info = "CHORD OF BAR " + std::to_string(step + 1) + ": CLICK TO CHANGE IT";
        else {
            const char* nm = lane == Lane::Lead ? "LEAD" : lane == Lane::Bass ? "BASS" : lane == Lane::Arp ? "ARP" : "DRUMS";
            info = std::string(nm) + " BAR " + std::to_string(bar + 1) + " STEP " + std::to_string(step % 16 + 1);
            if (lane == Lane::Lead) info += ", DEGREE " + std::string(1, kDegNames[deg]);
        }
        const int x = cellX(step);
        if (lane == Lane::Lead) c.frame(x, kLeadY + (14 - deg) * kLeadRow, kCw, kLeadRow, kCream, 1);
    }
    c.text7(8, 214, info, kMist);
    {
        const std::string e = rowOf(text_, Lane::Lead);
        const bool edited = port_.recipe().edited;
        c.text7(8, 226, edited ? "EDITED BY HAND: A NEW TUNE REPLACES THE UNLOCKED PARTS" : "THE TUNE AS MADE. EVERY CLICK CHANGES THE TEXT", edited ? kGold : kSteel);
        c.text7(8, 238, "SLIDES: THE STEP BEFORE A NOTE BECOMES A SLUR", kSteel);
        (void)e;
    }
    // the grid is one control; its cells are found by position
    add({kGx, kLeadY, kViewSteps * kCw, kChordY + kChordH - kLeadY}, tCell, "CLICK TO CHANGE. DRAG A NOTE TO HOLD IT");
}

void HbScreen::patternClick(int x, int y, bool right, bool drag) {
    Lane lane; int step = 0, deg = 0;
    if (drag) {
        // dragging along a note's row holds it
        if (dragStep_ < 0 || (dragLane_ != Lane::Lead && dragLane_ != Lane::Bass)) return;
        const int s0 = patBar_ * 16;
        const int s = std::min(std::max(0, s0 + (x - kGx) / kCw), int(rows_.chords.size()) * 16 - 1);
        if (s <= dragStep_) return;
        std::string t = port_.tuneText();
        if (holdTo(t, dragLane_, dragStep_, s)) { std::string err; if (!port_.setTuneText(t, err)) toast(ui::upper(err).substr(0, 39)); }
        return;
    }
    if (!patternCell(x, y, lane, step, deg)) return;
    patternEdit(lane, step, deg, false, right);
    dragLane_ = lane; dragStep_ = step;
}

void HbScreen::patternEdit(Lane lane, int step, int value, bool, bool right) {
    std::string t = port_.tuneText();
    const std::string row = rowOf(t, lane);
    const char cur = lane == Lane::Chords ? (step < int(row.size()) ? row[std::size_t(step)] : '0') : cellAt(row, step);
    bool changed = false;
    Tool tool = right ? Tool::Erase : (tool_ == 1 ? Tool::Slide : tool_ == 2 ? Tool::Erase : Tool::Note);
    switch (lane) {
    case Lane::Lead:
        if (tool == Tool::Note && isDegree(cur) && degreeOf(cur) == value) tool = Tool::Erase;   // the same degree again takes the note away
        changed = editCell(t, lane, step, tool, value);
        break;
    case Lane::Bass: {
        static const char cyc[5] = {'-', 'r', 't', 'f', 'o'};
        int k = 0; for (int i = 0; i < 5; ++i) if (cyc[i] == cur) k = i;
        if (tool == Tool::Note) changed = k == 4 ? editCell(t, lane, step, Tool::Erase, 0) : editCell(t, lane, step, Tool::Note, cyc[k + 1]);
        else changed = editCell(t, lane, step, Tool::Erase, 0);
        break;
    }
    case Lane::Arp: {
        if (tool == Tool::Note) {
            const char nxt = cur == '2' ? '3' : cur == '3' ? '4' : cur == '4' ? '-' : '2';
            changed = nxt == '-' ? editCell(t, lane, step, Tool::Erase, 0) : editCell(t, lane, step, Tool::Note, nxt);
        } else changed = editCell(t, lane, step, Tool::Erase, 0);
        break;
    }
    case Lane::Drums:
        changed = editCell(t, lane, step, (tool == Tool::Erase || (cur >= '1' && cur <= '7' && ((cur - '0') & value))) ? Tool::Erase : Tool::Note, value);
        break;
    case Lane::Chords: {
        int d = cur - '0';
        d = (d + (right ? 6 : 1)) % 7;
        changed = editCell(t, lane, step, Tool::Note, d);
        break;
    }
    }
    if (!changed) return;
    std::string err;
    if (!port_.setTuneText(t, err)) toast(ui::upper(err).substr(0, 39));
}

// ---------------------------------------------------------------------------------------------------------- TUNE

bool HbScreen::laneLine(int line, Lane& lane, int& rowStart) const {
    if (line < 0 || line >= int(buf_.size())) return false;
    const std::string& s = buf_[std::size_t(line)];
    static const struct { const char* w; Lane l; } words[5] = {{"lead", Lane::Lead}, {"bass", Lane::Bass}, {"arp", Lane::Arp}, {"drums", Lane::Drums}, {"chords", Lane::Chords}};
    for (const auto& w : words) {
        const std::size_t n = std::char_traits<char>::length(w.w);
        if (s.compare(0, n, w.w) == 0 && s.size() > n && (s[n] == ' ' || s[n] == '\t')) {
            std::size_t p = n;
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
            lane = w.l; rowStart = int(p);
            return true;
        }
    }
    return false;
}

void HbScreen::bufferFromPort() {
    buf_.clear();
    const std::string t = port_.tuneText();
    std::size_t p = 0;
    while (p < t.size()) {
        std::size_t e = t.find('\n', p);
        if (e == std::string::npos) e = t.size();
        std::string l = t.substr(p, e - p);
        while (!l.empty() && l.back() == '\r') l.pop_back();
        buf_.push_back(l);
        p = e + 1;
    }
    if (buf_.empty()) buf_.push_back("");
    bufChanges_ = port_.changes();
    err_.clear(); errLine_ = 0;
    caretLine_ = std::min(caretLine_, int(buf_.size()) - 1);
    caretCol_ = std::min(caretCol_, int(buf_[std::size_t(caretLine_)].size()));
}

void HbScreen::bufferCommit() {
    std::string t;
    for (const auto& l : buf_) { t += l; t += '\n'; }
    std::string err;
    if (port_.setTuneText(t, err)) { err_.clear(); errLine_ = 0; bufChanges_ = port_.changes(); }
    else { err_ = err.empty() ? "THE TUNE DID NOT READ" : err; errLine_ = errorLine(err_); }
    dirty_ = true;
}

namespace {
bool allowed(Lane lane, char ch) {
    switch (lane) {
    case Lane::Lead: return isDegree(ch) || ch == '.' || ch == '~' || ch == '-';
    case Lane::Bass: return ch == 'r' || ch == 't' || ch == 'f' || ch == 'o' || ch == '.' || ch == '-';
    case Lane::Arp: return (ch >= '2' && ch <= '4') || ch == '.' || ch == '-';
    case Lane::Drums: return (ch >= '0' && ch <= '7') || ch == '.';
    default: return ch >= '0' && ch <= '6';
    }
}
}

bool HbScreen::typeChar(char ch) {
    if (caretLine_ < 0 || caretLine_ >= int(buf_.size())) return false;
    std::string& s = buf_[std::size_t(caretLine_)];
    Lane lane; int rs = 0;
    if (laneLine(caretLine_, lane, rs)) {
        if (caretCol_ < rs || caretCol_ >= int(s.size())) { toast("ROWS KEEP THEIR WIDTH. TYPE OVER A STEP"); return true; }
        if (s[std::size_t(caretCol_)] == '|') ++caretCol_;
        if (caretCol_ >= int(s.size())) return true;
        if (!allowed(lane, ch)) { toast(std::string("NOT ALLOWED IN THIS ROW: ") + ch); return true; }
        s[std::size_t(caretCol_)] = ch;
        ++caretCol_;
        if (caretCol_ < int(s.size()) && s[std::size_t(caretCol_)] == '|') ++caretCol_;
    } else {
        s.insert(std::size_t(caretCol_), 1, ch);
        ++caretCol_;
    }
    bufferCommit();
    keepCaretVisible();
    return true;
}

void HbScreen::keepCaretVisible() {
    caretLine_ = std::min(std::max(0, caretLine_), int(buf_.size()) - 1);
    if (caretLine_ < topLine_) topLine_ = caretLine_;
    if (caretLine_ >= topLine_ + tuneVisibleLines()) topLine_ = caretLine_ - tuneVisibleLines() + 1;
    Lane lane; int rs = 0;
    if (laneLine(caretLine_, lane, rs)) {
        const int rc = caretCol_ - rs, room = tuneVisibleCols() - rs;
        if (rc < leftCol_) leftCol_ = std::max(0, rc);
        if (rc >= leftCol_ + room) leftCol_ = rc - room + 1;
    } else {
        if (caretCol_ < leftCol_) leftCol_ = caretCol_;
        if (caretCol_ >= leftCol_ + tuneVisibleCols()) leftCol_ = caretCol_ - tuneVisibleCols() + 1;
    }
}

void HbScreen::caretFromMouse(int x, int y) {
    if (buf_.empty()) return;
    caretLine_ = std::min(std::max(0, topLine_ + (y - 46) / 9), int(buf_.size()) - 1);
    const std::string& s = buf_[std::size_t(caretLine_)];
    Lane lane; int rs = 0;
    int col;
    if (laneLine(caretLine_, lane, rs)) {
        const int cx = (x - 24) / 6;
        col = cx < rs ? rs : rs + leftCol_ + (cx - rs);
        col = std::min(col, std::max(rs, int(s.size()) - 1));
        if (col < int(s.size()) && s[std::size_t(col)] == '|') ++col;
    } else {
        col = std::min(leftCol_ + std::max(0, (x - 24) / 6), int(s.size()));
    }
    caretCol_ = std::max(0, col);
    keepCaretVisible();
}

bool HbScreen::tuneKey(int vk, char ch, int mods) {
    using namespace Steinberg::VirtualKey;
    if (buf_.empty()) bufferFromPort();
    std::string& s = buf_[std::size_t(caretLine_)];
    Lane lane; int rs = 0;
    const bool inLane = laneLine(caretLine_, lane, rs);
    auto skipBar = [&](int dir) {
        const std::string& t = buf_[std::size_t(caretLine_)];
        if (inLane && caretCol_ >= 0 && caretCol_ < int(t.size()) && t[std::size_t(caretCol_)] == '|') caretCol_ += dir;
    };
    if ((mods & kCtrl) && (ch == 'z' || ch == 'Z')) { if (port_.undo()) { bufChanges_ = ~0u; } return true; }
    if (mods & kCtrl) return false;
    switch (vk) {
    case KEY_LEFT: caretCol_ = std::max(inLane ? rs : 0, caretCol_ - 1); skipBar(-1); break;
    case KEY_RIGHT: caretCol_ = std::min(inLane ? std::max(rs, int(s.size()) - 1) : int(s.size()), caretCol_ + 1); skipBar(+1); break;
    case KEY_UP: case KEY_DOWN: {
        caretLine_ = std::min(std::max(0, caretLine_ + (vk == KEY_UP ? -1 : 1)), int(buf_.size()) - 1);
        Lane l2; int r2 = 0;
        const bool lane2 = laneLine(caretLine_, l2, r2);
        const std::string& t = buf_[std::size_t(caretLine_)];
        caretCol_ = std::min(caretCol_, lane2 ? std::max(r2, int(t.size()) - 1) : int(t.size()));
        if (lane2) caretCol_ = std::max(caretCol_, r2);
        break;
    }
    case KEY_HOME: caretCol_ = inLane ? rs : 0; break;
    case KEY_END: caretCol_ = inLane ? std::max(rs, int(s.size()) - 1) : int(s.size()); break;
    case KEY_PAGEUP: caretLine_ = std::max(0, caretLine_ - tuneVisibleLines()); caretCol_ = 0; break;
    case KEY_PAGEDOWN: caretLine_ = std::min(int(buf_.size()) - 1, caretLine_ + tuneVisibleLines()); caretCol_ = 0; break;
    case KEY_BACK:
        if (inLane) { caretCol_ = std::max(rs, caretCol_ - 1); skipBar(-1); }
        else if (caretCol_ > 0) { s.erase(std::size_t(caretCol_ - 1), 1); --caretCol_; bufferCommit(); }
        else if (caretLine_ > 0) { const int len = int(buf_[std::size_t(caretLine_ - 1)].size()); buf_[std::size_t(caretLine_ - 1)] += s; buf_.erase(buf_.begin() + caretLine_); --caretLine_; caretCol_ = len; bufferCommit(); }
        break;
    case KEY_DELETE:
        if (inLane) { if (lane != Lane::Chords && caretCol_ < int(s.size()) && s[std::size_t(caretCol_)] != '|') { s[std::size_t(caretCol_)] = lane == Lane::Drums ? '.' : '.'; bufferCommit(); } }
        else if (caretCol_ < int(s.size())) { s.erase(std::size_t(caretCol_), 1); bufferCommit(); }
        else if (caretLine_ + 1 < int(buf_.size())) { s += buf_[std::size_t(caretLine_ + 1)]; buf_.erase(buf_.begin() + caretLine_ + 1); bufferCommit(); }
        break;
    case KEY_RETURN: case KEY_ENTER:
        if (inLane) { if (caretLine_ + 1 < int(buf_.size())) { ++caretLine_; Lane l2; int r2 = 0; caretCol_ = laneLine(caretLine_, l2, r2) ? r2 : 0; } }
        else {
            const std::string rest = s.substr(std::size_t(caretCol_));
            s.erase(std::size_t(caretCol_));
            buf_.insert(buf_.begin() + caretLine_ + 1, rest);
            ++caretLine_; caretCol_ = 0;
            bufferCommit();
        }
        break;
    default:
        if (ch >= 32 && ch < 127) return typeChar(ch);
        return false;
    }
    keepCaretVisible();
    dirty_ = true;
    return true;
}

void HbScreen::colorLine(const std::string& l, int, std::vector<std::uint8_t>& col) const {
    col.assign(l.size(), kCream);
    // words
    std::size_t i = 0;
    int word = 0;
    Lane lane; int rs = 0;
    bool isLane = false;
    {
        static const char* const w[5] = {"lead", "bass", "arp", "drums", "chords"};
        for (int k = 0; k < 5; ++k) { const std::size_t n = std::char_traits<char>::length(w[k]); if (l.compare(0, n, w[k]) == 0 && l.size() > n && l[n] == ' ') { isLane = true; lane = Lane(k); } }
        if (isLane) { rs = 0; while (rs < int(l.size()) && l[std::size_t(rs)] != ' ') ++rs; while (rs < int(l.size()) && l[std::size_t(rs)] == ' ') ++rs; }
    }
    if (isLane) {
        for (int k = 0; k < rs && k < int(l.size()); ++k) col[std::size_t(k)] = kOrange;
        for (std::size_t k = std::size_t(rs); k < l.size(); ++k) {
            const char ch = l[k];
            std::uint8_t cc = kCream;
            if (ch == '|') cc = kMist;
            else if (ch == '.') cc = kSteel;
            else if (ch == '-') cc = kSlate;
            else if (ch == '~') cc = kGold;
            else if (lane == Lane::Bass) cc = kOrange;
            else if (lane == Lane::Drums) cc = kRed;
            else if (lane == Lane::Chords) cc = kCream;
            else cc = kSky;
            col[k] = cc;
        }
        return;
    }
    while (i < l.size()) {
        while (i < l.size() && l[i] == ' ') ++i;
        std::size_t j = i;
        while (j < l.size() && l[j] != ' ') ++j;
        if (j > i) {
            const std::string w = l.substr(i, j - i);
            std::uint8_t cc = kCream;
            bool num = true;
            for (char ch : w) if (ch < '0' || ch > '9') num = false;
            if (word == 0 || w == "tps" || w == "key" || w == "mode" || w == "lead" || w == "glide" || w == "every" || w == "for") cc = kOrange;
            else if (num) cc = kSky;
            else cc = kGold;
            for (std::size_t k = i; k < j; ++k) col[k] = cc;
            ++word;
        }
        i = j;
    }
}

void HbScreen::drawTune(Canvas& c) {
    if (buf_.empty() || (port_.changes() != bufChanges_)) bufferFromPort();
    c.text7(8, 31, ui::fit(ui::upper(port_.tuneName()), 20) + ".TUNE", kAmber);
    pButton(c, {196, 28, 56, 12}, "SAVE FILE", tSaveTune, "WRITE THE TUNE TO ITS FILE IN YOUR FOLDER", false);
    pButton(c, {256, 28, 56, 12}, "LOAD FILE", tLoadTune, "READ THE FILE AGAIN (EDITED ELSEWHERE)", false);
    const Rect area {6, 44, 308, 160};
    ui::panel(c, area, kInk, editing_ ? kAmber : kSlate);
    const bool playing = playStep_ >= 0 && now_ - playSeenAt_ < 1.5 && playSection_ == 0;
    std::vector<std::uint8_t> col;
    for (int v = 0; v < tuneVisibleLines(); ++v) {
        const int ln = topLine_ + v;
        if (ln >= int(buf_.size())) break;
        const std::string& s = buf_[std::size_t(ln)];
        const int y = 47 + v * 9;
        if (errLine_ == ln + 1) c.rect(7, y - 1, 306, 9, kWine);
        colorLine(s, ln, col);
        c.text7(8, y, std::to_string(ln + 1), kSlate);
        Lane lane; int rs = 0;
        const bool isLane = laneLine(ln, lane, rs);
        // the step that sounds now
        if (isLane && playing) {
            const int idx = lane == Lane::Chords ? playStep_ / 16 : rowIndex(playStep_);
            const int sc = idx - leftCol_;
            if (sc >= 0 && sc < tuneVisibleCols() - rs && rs + idx < int(s.size()) + 0 && idx < int(s.size()) - rs + 1) c.rect(24 + (rs + sc) * 6 - 1, y - 1, 7, 9, kDeep);
        }
        for (int k = 0; k < int(s.size()); ++k) {
            int sc;
            if (isLane) { if (k < rs) sc = k; else { const int rcol = k - rs - leftCol_; if (rcol < 0) continue; sc = rs + rcol; } }
            else { sc = k - leftCol_; if (sc < 0) continue; }
            if (sc >= tuneVisibleCols()) break;
            c.text7(24 + sc * 6, y, std::string(1, s[std::size_t(k)]), col[std::size_t(k)]);
        }
        if (editing_ && ln == caretLine_ && std::fmod(now_, 1.0) < 0.6) {
            int sc;
            if (isLane && caretCol_ >= rs) sc = rs + (caretCol_ - rs - leftCol_); else sc = caretCol_ - leftCol_;
            if (sc >= 0 && sc < tuneVisibleCols()) c.rect(24 + sc * 6 - 1, y + 8, 7, 1, kAmber);
        }
    }
    add(area, tTextArea, "CLICK, THEN TYPE. ROWS KEEP THEIR WIDTH");
    // the message
    const Rect msg {6, 208, 308, 32};
    ui::panel(c, msg, kNight, err_.empty() ? kSlate : kRed);
    if (err_.empty()) {
        c.text7(12, 213, "THE TUNE READS. THE SOUND FOLLOWS EVERY KEY.", kGold);
        c.text7(12, 224, "LEAD 0-9 A-E . ~ -   BASS R T F O   ARP 2 3 4   DRUMS 1-7", kSteel);
    } else {
        std::string e = err_;
        const std::size_t p = e.find(": ");
        if (e.compare(0, 6, "music:") == 0 && p != std::string::npos) e = e.substr(7);
        c.text7(12, 213, "NOT A TUNE YET. THE LAST GOOD ONE PLAYS:", kRed);
        c.text7(12, 224, ui::fit(ui::upper(e), 50), kCream);
    }
    c.text7(8, 244, "CTRL-Z: UNDO.  ARROWS, HOME, END, PAGE KEYS MOVE.", kSteel);
}

} // namespace hb
