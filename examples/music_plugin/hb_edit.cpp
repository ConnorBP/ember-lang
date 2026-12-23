#include "hb_edit.hpp"

#include <algorithm>
#include <cstring>

namespace hb {

namespace {
const char* laneWord(Lane l) {
    switch (l) { case Lane::Lead: return "lead"; case Lane::Bass: return "bass"; case Lane::Arp: return "arp"; case Lane::Drums: return "drums"; default: return "chords"; }
}
bool startsWithWord(const std::string& t, std::size_t at, const char* w) {
    const std::size_t n = std::strlen(w);
    if (t.compare(at, n, w) != 0) return false;
    const std::size_t e = at + n;
    return e < t.size() && (t[e] == ' ' || t[e] == '\t');
}
}

RowSpan findRow(const std::string& text, Lane lane) {
    RowSpan r;
    std::size_t at = 0;
    int line = 0;
    while (at < text.size()) {
        std::size_t e = text.find('\n', at);
        if (e == std::string::npos) e = text.size();
        // the main section ends at the first `section` line; the lane lines after it belong to that section
        if (text.compare(at, 7, "section") == 0) break;
        if (startsWithWord(text, at, laneWord(lane))) {
            std::size_t p = at + std::strlen(laneWord(lane));
            while (p < e && (text[p] == ' ' || text[p] == '\t')) ++p;
            std::size_t q = e;
            while (q > p && (text[q - 1] == '\r' || text[q - 1] == ' ')) --q;
            r.line = std::size_t(line); r.rowStart = p; r.rowEnd = q; r.found = true;
            return r;
        }
        at = e + 1; ++line;
    }
    return r;
}

std::string rowOf(const std::string& text, Lane lane) {
    const RowSpan s = findRow(text, lane);
    return s.found ? text.substr(s.rowStart, s.rowEnd - s.rowStart) : std::string();
}

char cellAt(const std::string& row, int step) {
    const int i = rowIndex(step);
    return (step >= 0 && i < int(row.size())) ? row[std::size_t(i)] : '.';
}

std::string fixSlurs(std::string row) {
    for (int guard = 0; guard < 256; ++guard) {
        int bad = -1;
        for (int k = 0; k < int(row.size()) && bad < 0; ++k) {
            if (row[std::size_t(k)] != '~') continue;
            bool before = false;
            int dist = 1;
            for (int j = k - 1; j >= 0 && dist <= 15; --j) {
                const char c = row[std::size_t(j)];
                if (c == '|') continue;
                if (isDegree(c)) { before = true; break; }
                if (c != '.') break;
                ++dist;
            }
            if (!before) { bad = k; break; }
            int n = k + 1;
            while (n < int(row.size()) && row[std::size_t(n)] == '|') ++n;
            if (n >= int(row.size())) n = 0;
            if (!isDegree(row[std::size_t(n)])) bad = k;
        }
        if (bad < 0) break;
        row[std::size_t(bad)] = '.';
    }
    return row;
}

namespace {
void put(std::string& row, int idx, char c) {
    while (int(row.size()) <= idx) row.push_back('.');
    row[std::size_t(idx)] = c;
}
}

bool editCell(std::string& text, Lane lane, int step, Tool tool, int value) {
    const RowSpan sp = findRow(text, lane);
    if (!sp.found || step < 0) return false;
    std::string row = text.substr(sp.rowStart, sp.rowEnd - sp.rowStart);
    const std::string before = row;
    if (lane == Lane::Chords) {
        if (step >= int(row.size())) return false;
        if (tool == Tool::Erase || value < 0 || value > 6) return false;
        row[std::size_t(step)] = char('0' + value);
    } else {
        const int idx = rowIndex(step);
        if (idx >= int(row.size()) || row[std::size_t(idx)] == '|') return false;
        const char c = row[std::size_t(idx)];
        if (lane == Lane::Lead) {
            if (tool == Tool::Slide) {
                // the slur INTO the note at this step: the step before it becomes '~' (or '.' when it already is one)
                if (!isDegree(c)) return false;
                int pstep = step - 1;
                if (pstep < 0) pstep = std::max(1, int((row.size() + 1) / 17)) * 16 - 1;
                const int pidx = rowIndex(pstep);
                const char pc = pidx < int(row.size()) ? row[std::size_t(pidx)] : '.';
                if (pc != '.' && pc != '~') return false;
                put(row, pidx, pc == '~' ? '.' : '~');
            } else {
                put(row, idx, tool == Tool::Note ? degreeChar(value < 0 ? 0 : value > 14 ? 14 : value) : '-');
            }
            row = fixSlurs(row);
        } else if (lane == Lane::Bass) {
            if (tool == Tool::Erase) put(row, idx, '-');
            else put(row, idx, char(value));
        } else if (lane == Lane::Arp) {
            if (tool == Tool::Erase) put(row, idx, '-');
            else put(row, idx, c == char(value) ? '-' : char(value));
        } else {
            int v = (c >= '1' && c <= '7') ? c - '0' : 0;
            if (tool == Tool::Erase) v &= ~value; else v |= value;
            put(row, idx, v ? char('0' + v) : '.');
        }
    }
    if (row == before) return false;
    text.replace(sp.rowStart, sp.rowEnd - sp.rowStart, row);
    return true;
}

bool holdTo(std::string& text, Lane lane, int step, int to) {
    const RowSpan sp = findRow(text, lane);
    if (!sp.found || (lane != Lane::Lead && lane != Lane::Bass)) return false;
    std::string row = text.substr(sp.rowStart, sp.rowEnd - sp.rowStart);
    const std::string before = row;
    const int last = std::min(to, step + 15);
    for (int s = step + 1; s <= last; ++s) {
        const int i = rowIndex(s);
        if (i >= int(row.size())) break;
        if (row[std::size_t(i)] == '|') continue;
        row[std::size_t(i)] = '.';
    }
    if (lane == Lane::Lead) row = fixSlurs(row);
    if (row == before) return false;
    text.replace(sp.rowStart, sp.rowEnd - sp.rowStart, row);
    return true;
}

int errorLine(const std::string& m) {
    const std::size_t p = m.find("line ");
    if (p == std::string::npos) return 0;
    int n = 0;
    for (std::size_t i = p + 5; i < m.size() && m[i] >= '0' && m[i] <= '9'; ++i) n = n * 10 + (m[i] - '0');
    return n;
}

} // namespace hb
