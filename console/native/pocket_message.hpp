// console/native/pocket_message.hpp - the message screen of the native Ember Pocket program (SDL-free, game-free).
//
// A title, a few lines and two or three choices, drawn over the game's last picture in the console's own look: the 160 x 144
// picture, the 3x5 console font, a pad to choose with. It owns its picture (160 x 144 palette indices) and its 16 colours, both
// made from a COPY of the game's last picture taken when the screen opens, so it never reads the game's code or memory again:
// a game that trapped, or a broken palette, cannot spoil it. The frontend shows indices() and palette() where it showed the
// game's own picture, at backlight 100 and without a light plane.
//
// This is the plain interface the other parts of the program use to talk to the player (the stop and pause screens of
// pocket_stop.hpp today; the shader system's "drawn without its graphics" and "try again" next):
//
//     Message m;
//     m.title = "SHADER OFF";
//     m.add("THIS GAME IS DRAWN WITHOUT ITS GRAPHICS.");          // wrapped to the panel; add("") is a small gap
//     m.add("TRY AGAIN WITH THE GRAPHICS ON?", Tone::Dim);
//     m.choices = {{"TRY AGAIN", kMsgUserBase}, {"CARRY ON", kMsgUserBase + 1}};
//     m.cancel_id = kMsgUserBase + 1;                             // what B chooses (-1: B does nothing)
//     screen.open(m, fb, palette, held);                                // fb and palette are copied; either may be null
//     ... every tick:  int id = screen.step(pad_bits);            // -1 until a choice is made
//
// Ids below kMsgUserBase belong to the program's own screens; a caller picks its own from kMsgUserBase up.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ember::pocket {

constexpr int kMsgW = 160;
constexpr int kMsgH = 144;

// Choice ids of the program's own screens.
constexpr int kMsgNone = -1;
constexpr int kMsgAgain = 1;    // start the game again
constexpr int kMsgMenu = 2;     // back to the launcher
constexpr int kMsgResume = 3;   // go on with the game
constexpr int kMsgQuit = 4;     // leave the program
constexpr int kMsgUserBase = 100;

enum class Tone : uint8_t { Text = 0, Dim = 1, Accent = 2 };

struct MessageLine {
    std::string text;
    Tone tone = Tone::Text;
};
struct MessageChoice {
    std::string label;
    int id = 0;
    std::string value;                    // adjustable screens: what the row is set to, drawn at its right end between < and >
};
struct Message {
    std::string title;                    // drawn at double size (up to 17 letters)
    std::vector<MessageLine> lines;
    std::vector<MessageChoice> choices;   // one to three (adjustable: one to seven)
    bool adjustable = false;              // a settings screen: Left and Right change the selected row (take_adjust), the rows show their value
    int first = 0;                        // the choice that is selected when the screen opens
    int cancel_id = kMsgNone;             // chosen by B; kMsgNone: B does nothing
    void add(const std::string& t, Tone tone = Tone::Text) { lines.push_back({t, tone}); }
};

// The pad bits of the Ember Pocket buttons (the same values as pocket_host.hpp's kBtn*; repeated so this header stands alone).
constexpr int kMsgBtnLeft = 1 << 0, kMsgBtnRight = 1 << 1, kMsgBtnUp = 1 << 2, kMsgBtnDown = 1 << 3, kMsgBtnA = 1 << 4, kMsgBtnB = 1 << 5, kMsgBtnStart = 1 << 6;

// Letters of one line of the panel (4 pixels each).
constexpr int kMsgLineChars = 34;
// Break `text` into lines of at most `width` letters at the spaces (a longer word is cut). Upper case, ASCII only: the font has
// nothing else, so any other byte becomes '?'.
std::vector<std::string> wrap_message_text(const std::string& text, int width = kMsgLineChars);

// Draw `text` (3x5 font, upper case) with its top left corner at (x, y) into a 160 x 144 picture of palette indices, on a box of colour `bg`
// (the speed counter of the settings screen uses it on a copy of the game's picture).
void stamp_text(uint8_t* idx, int x, int y, const std::string& text, int fg, int bg);

class MessageScreen {
public:
    // Show `m` over a copy of `fb` (160 x 144 indices into `pal_rgba`, 16 x RGBA bytes). Either may be null (a plain dark ground).
    // `held_bits`: the buttons that are down right now; each is ignored until it has been up once, so a player who is still
    // pressing A when the game stops does not choose by accident.
    void open(const Message& m, const uint8_t* fb, const uint8_t* pal_rgba, int held_bits = 0);
    void close();
    bool active() const { return active_; }
    // One tick of the pad. Returns the chosen id, or kMsgNone. Up and Down move, A chooses, B chooses cancel_id (Start does not: it belongs to the menu chord, and a Start pressed a moment before Select would choose by accident).
    int step(int bits);
    int selected() const { return sel_; }
    // Adjustable screens: Left (-1) or Right (+1) pressed on the selected row, once per press; 0 when there was none. `row` is that row.
    int take_adjust(int* row = nullptr) { const int d = adjust_; adjust_ = 0; if (row) *row = sel_; return d; }
    // Change what row `i` shows (its label and value) and redraw: the change is visible at once.
    void set_row(int i, const std::string& label, const std::string& value);
    int choice_count() const { return int(msg_.choices.size()); }

    // What to show: 160 x 144 indices, the 16 colours as RGBA bytes, and the (all zero) glow table the display model wants.
    const uint8_t* indices() const { return idx_; }
    const uint8_t* palette() const { return pal_; }
    static const uint8_t* glow();
    // The flat picture as ABGR8888 pixels, w * h = 160 * 144.
    void render_rgba(uint32_t* dst) const;
    // True once after open() or a change of the selection: the picture changed.
    bool take_changed() { const bool c = changed_; changed_ = false; return c; }

private:
    void draw();
    Message msg_;
    uint8_t base_[kMsgW * kMsgH] = {};   // the game's last picture, mapped onto colours 0..11, dimmed
    uint8_t idx_[kMsgW * kMsgH] = {};
    uint8_t pal_[64] = {};
    bool active_ = false, changed_ = false;
    int sel_ = 0;
    int prev_bits_ = 0, blocked_ = 0, adjust_ = 0;
};

}  // namespace ember::pocket
