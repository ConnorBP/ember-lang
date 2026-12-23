// hb_edit.hpp - edits of the tune text that the window makes: one cell of a row, the rows' own rules (a slide '~' needs a note
// before and after it, as the console's parser demands), and where a lane's row sits in the text. Pure functions on strings;
// the plain C++ twin of the Music tool's editCell / fixSlurRow (web/console/music_kit.js), checked by hb_ui against that rule.
#pragma once

#include <string>

namespace hb {

enum class Lane { Lead, Bass, Arp, Drums, Chords };
enum class Tool { Note, Slide, Erase };

inline bool isDegree(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'e'); }
inline int degreeOf(char c) { return c <= '9' ? c - '0' : 10 + (c - 'a'); }
inline char degreeChar(int d) { return d < 10 ? char('0' + d) : char('a' + (d - 10)); }

// the first line of the main section that starts with the lane's word: its [begin, end) of the whole line, and where the row starts
struct RowSpan { std::size_t line {0}, rowStart {0}, rowEnd {0}; bool found {false}; };
RowSpan findRow(const std::string& text, Lane lane);

// the row of a lane, as written (with the '|' bar lines)
std::string rowOf(const std::string& text, Lane lane);

// index in the row of a logical step (the bar lines sit at 16, 33, ...)
inline int rowIndex(int step) { return step + step / 16; }

// '~' that no longer has a note before it (within 15 steps) or after it become '.'
std::string fixSlurs(std::string row);

// Put one cell. Lead: Note puts degree `value` (0..14), Erase writes '-', Slide toggles the slur into the note at the step.
// Bass: Note puts value = 'r' 't' 'f' 'o'; Erase '-'. Arp: Note puts '2' '3' '4'; Erase '-'. Drums: `value` is the bit (1 kick, 2 snare, 4 hat),
// Note sets it, Erase clears it. Chords: `step` is the bar, `value` the digit 0..6. Returns false when nothing changed.
bool editCell(std::string& text, Lane lane, int step, Tool tool, int value);

// A hold written after a note: '.' from step+1 to `to` (for dragging a note longer)
bool holdTo(std::string& text, Lane lane, int step, int to);

// What is at a step: the character
char cellAt(const std::string& row, int step);

// "line N" of the parser's message, or 0 when it names none
int errorLine(const std::string& message);

} // namespace hb
