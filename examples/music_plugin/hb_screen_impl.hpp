// hb_screen_impl.hpp - the class behind makeScreen: Hearthbox's window in the look of Cinderbox (the same title bar, preset box,
// tabs and help line, the same toolkit of knobs, sliders and buttons from filter_ui.hpp). Pages: MAKE, PARTS, PATTERN, TUNE, SETUP,
// and the preset browser over them. Immediate mode: every draw lists the controls it drew (`hits_`), and the mouse and tests use
// that list, so a control that is drawn is a control that works.
#pragma once

#include "hb_edit.hpp"
#include "hb_params.hpp"
#include "hb_presets.hpp"
#include "hb_screen.hpp"

#include "filter_ui.hpp"

#include <array>
#include <string>
#include <vector>

namespace hb {

namespace ui = fp::ui;

class HbScreen final : public shell::Screen {
public:
    static constexpr int kPartsN = 5;
    enum Page { pgMake = 0, pgParts = 1, pgPattern = 2, pgTune = 3, pgSetup = 4, pgCount = 5 };
    // what a control does (Hit::tag)
    enum Tag {
        tNone = 0, tTab, tPresetPrev, tPresetNext, tPresetOpen, tSafety, tClosePresets, tPickPreset, tSavePreset, tUserPrev, tUserNext,
        tMood, tKey, tModeCycle, tSeedNext, tSeedPrev, tNewTune, tNewSeed, tReroll, tLock, tSlides, tToggleArp, tToggleDrums, tBars, tVary,
        tUndo, tSaveMidi, tOpenFolder, tListen, tSelectPart, tParam, tParamKnob, tParamCycle, tParamSeg, tParamToggle, tParamNote,
        tBarsPrev, tBarsNext, tTool, tCell, tSaveTune, tLoadTune, tTextArea, tDisabled,
    };
    struct Hit {
        ui::Rect r;
        int tag {tNone};
        std::size_t idx {0};              // parameter index for the param tags
        int a {0}, b {0};                 // tag-specific: a part, a position, a row
        std::string help;
        bool dim {false};
    };

    explicit HbScreen(Port& p);

    void draw(shell::Canvas& c, double t) override;
    void clock(double t) override { now_ = t; }
    bool animating() override;
    void mouseMove(int x, int y, int buttons, int mods) override;
    void mouseDown(int x, int y, int button, int mods, bool dbl) override;
    void mouseUp(int x, int y, int button, int mods) override;
    void wheel(int x, int y, float notches, int mods) override;
    bool key(int vk, Steinberg::char16 ch, int mods, bool down) override;
    void pointerLeft() override;
    void closing() override;

    // for the tests
    int page() const { return page_; }
    bool presetsOpen() const { return presetsOpen_; }
    bool editing() const { return editing_; }
    const std::vector<Hit>& hits() const { return hits_; }
    void layoutNow(shell::Canvas& c) { draw(c, now_); }
    int editLine() const { return caretLine_; }
    int editCol() const { return caretCol_; }
    const std::vector<std::string>& buffer() const { return buf_; }
    std::string errorText() const { return err_; }
    bool bufferValid() const { return err_.empty(); }
    void setPage(int p);

private:
    // ---- helpers
    std::size_t pidx(std::uint32_t id) const { return paramIndex(id); }
    double plain(std::uint32_t id) const { const std::size_t i = paramIndex(id); return params()[i].toPlain(port_.get(i)); }
    void setPlain(std::uint32_t id, double v);
    void setNorm(std::size_t idx, double n);
    void setNormDrag(double n);
    void caretFromMouse(int x, int y);
    void toast(const std::string& s, double secs = 3.0) { toast_ = s; toastUntil_ = now_ + secs; dirty_ = true; }
    Hit& add(const ui::Rect& r, int tag, const std::string& help, int a = 0, int b = 0, std::size_t idx = 0);
    int hitAt(int x, int y) const;
    void activate(const Hit& h, int x, int y, int mods, bool right, bool dbl);
    void stepParam(std::size_t idx, int dir);
    void runTag(const Hit& h, int mods, bool right);
    void refreshCache();

    // ---- widgets on a page
    void pButton(shell::Canvas& c, const ui::Rect& r, const std::string& label, int tag, const std::string& help, bool lit = false, int a = 0, int b = 0, bool dim = false);
    void pSlider(shell::Canvas& c, const ui::Rect& r, std::uint32_t id, const std::string& label, const std::string& help, const std::string& valueOverride = "");
    void pCycle(shell::Canvas& c, const ui::Rect& r, std::uint32_t id, const std::string& label, const std::string& help);
    void pSegments(shell::Canvas& c, int x, int y, int w, int h, std::uint32_t id, const std::vector<int>& dimPositions, const std::string& help, const std::vector<std::string>& shortNames = {});
    void pToggle(shell::Canvas& c, const ui::Rect& r, std::uint32_t id, const std::string& label, const std::string& help);
    void pKnob(shell::Canvas& c, int cx, int cy, int radius, std::uint32_t id, const std::string& label, const std::string& help, bool live);

    // ---- pages
    void chrome(shell::Canvas& c);
    void drawMake(shell::Canvas& c);
    void drawParts(shell::Canvas& c);
    void drawPattern(shell::Canvas& c);
    void drawTune(shell::Canvas& c);
    void drawSetup(shell::Canvas& c);
    void drawPresets(shell::Canvas& c);
    void moodIcon(shell::Canvas& c, int cx, int cy, int mood, bool lit);
    void miniPattern(shell::Canvas& c, const ui::Rect& r, int part);

    // ---- making
    void newTune(int part = -1);
    void autoName(Recipe& r);
    void applyPreset(const Preset& p);
    void stepPreset(int dir);
    std::vector<const Preset*> allPresets();
    void refreshUser();

    // ---- pattern
    void patternClick(int x, int y, bool right, bool drag);
    bool patternCell(int x, int y, Lane& lane, int& step, int& degree) const;
    void patternEdit(Lane lane, int step, int value, bool drag, bool right);

    // ---- tune text
    void bufferFromPort();
    void bufferCommit();
    bool laneLine(int line, Lane& lane, int& rowStart) const;
    bool typeChar(char ch);
    bool tuneKey(int vk, char ch, int mods);
    void keepCaretVisible();
    int tuneVisibleLines() const { return 16; }
    int tuneVisibleCols() const { return 47; }
    void colorLine(const std::string& line, int lineNo, std::vector<std::uint8_t>& col) const;

    Port& port_;
    int page_ {pgMake};
    double now_ {0};
    bool dirty_ {true};
    std::vector<Hit> hits_;
    int hover_ {-1};
    int mx_ {-1}, my_ {-1};
    bool mouseIn_ {false};
    int drag_ {-1};                       // the Hit being dragged (an index into hits_, kept by what it is)
    std::size_t dragIdx_ {0};
    int dragTag_ {0}, dragX_ {0}, dragY_ {0};
    double dragStart_ {0};
    bool dragEditOpen_ {false};
    Lane dragLane_ {Lane::Lead};
    int dragStep_ {-1};
    std::string toast_; double toastUntil_ {0};
    std::string help_;
    std::uint32_t seenChanges_ {~0u};
    std::uint64_t sig_ {0};
    int shownMeter_ {-1};
    // preset browser
    bool presetsOpen_ {false};
    std::vector<Preset> user_;
    int userPage_ {0};
    std::uint32_t presetBase_ {0};
    bool presetApplied_ {false};
    // cached reading of the tune
    std::string text_;
    Rows rows_;
    TuneInfo info_;
    // lamps: the part's note count last seen, and when it last grew
    std::uint32_t seenNotes_[kPartsN] {};
    double lampAt_[kPartsN] {-10, -10, -10, -10, -10};
    // playhead
    int playStep_ {-1}, playSection_ {0};
    double playSeenAt_ {-10};
    // pattern page
    int patBar_ {0};
    int tool_ {0};
    // the text page
    std::vector<std::string> buf_;
    int caretLine_ {0}, caretCol_ {0}, topLine_ {0}, leftCol_ {0}, headCol_ {0};      // leftCol_ scrolls the rows, headCol_ the other lines
    bool editing_ {false};
    std::string err_;
    int errLine_ {0};
    std::uint32_t bufChanges_ {~0u};
    bool bufDirty_ {false};
};

inline const char* partName(int p) { static const char* n[5] = {"LEAD", "BASS", "ARP", "CHORDS", "DRUMS"}; return n[p % 5]; }

} // namespace hb
