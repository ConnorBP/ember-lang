// filter_screen_impl.hpp - the class behind makeFilterScreen: the chrome (title bar, preset box, tabs, help line),
// the boot, and three pages (carts, sound, code) with an overlay for the presets. Drawn with the console's palette and
// font; every control is a Ctl in a list so that mouse, keyboard and hit tests share one description.
#pragma once

#include "filter_presets.hpp"
#include "filter_screen.hpp"
#include "filter_ui.hpp"

#include <array>
#include <string>
#include <vector>

namespace fp {

class FilterScreen final : public shell::Screen {
public:
    enum Page { kCarts = 0, kSound = 1, kCode = 2, kBoot = 9 };
    enum Tag { kTabCarts = 1, kTabSound, kTabCode, kSlotA, kSlotB, kPresetPrev, kPresetNext, kPresetOpen, kSafety, kSkipIntro,
               kEditCopy, kOpenEditor, kOpenFolder, kNewScript, kUseFile, kKeepThis, kJumpKnobs, kJumpProcess, kSavePreset, kClosePresets, kUserPrev, kUserNext,
               kPickFilter };

    explicit FilterScreen(ParamPort& p);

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

    // for the tests: what the screen is showing and where its controls are
    int page() const { return page_; }
    int slot() const { return slot_; }
    bool presetsOpen() const { return presetsOpen_; }
    const std::vector<ui::Ctl>& controls() const { return ctls_; }
    int focus() const { return focus_; }
    int codeScroll() const { return scroll_; }
    ui::Rect presetBox() const { return {100, 4, 150, 17}; }
    std::string shownName() const;                         // the preset name as the title bar shows it, with its star
    bool presetModified() const;
    void layoutNow() { ensureLayout(); }

private:
    // ---- shared
    std::size_t pi(int slot, std::uint32_t n) const;
    double val(std::size_t idx) { return port_.get(idx); }
    double plain(std::size_t idx);
    int filterPos(int slot);
    void edit(std::size_t idx, double norm);               // begin, set, end
    void setList(std::size_t idx, int pos);
    void toast(const std::string& s) { toast_ = s; toastUntil_ = now_ + 3.0; dirty_ = true; }
    void ensureLayout();
    void buildLayout();
    void chrome(shell::Canvas& c);
    void drawBoot(shell::Canvas& c, double t);
    void drawCarts(shell::Canvas& c);
    void drawSound(shell::Canvas& c);
    void drawCode(shell::Canvas& c);
    void drawCurve(shell::Canvas& c, const ui::Rect& r);
    void drawPresets(shell::Canvas& c);
    void drawCart(shell::Canvas& c, const ui::Ctl& ctl, bool hot, bool focus);
    void drawControl(shell::Canvas& c, std::size_t i);
    void slotStrip(shell::Canvas& c);
    void setPage(int p);
    void setSlot(int s);
    void activate(const ui::Ctl& ctl, int mods, bool dbl, int x, int y);
    void stepControl(const ui::Ctl& ctl, int dir, bool fine);
    void resetControl(const ui::Ctl& ctl);
    void runTag(int tag);
    int hit(int x, int y) const;
    std::uint64_t paramSig(int slot);
    std::string helpFor(const ui::Ctl& c);

    // ---- presets
    void applyPreset(const Preset& p);
    void stepPreset(int dir);
    std::vector<const Preset*> allPresets();
    void refreshUserPresets();
    std::vector<double> currentPlain();
    void presetLayout(std::vector<std::pair<ui::Rect, const Preset*>>& rows, std::vector<std::pair<ui::Rect, std::string>>& heads);
    const Preset* findPreset(const std::string& name);

    // ---- the code page
    struct CodeView { std::vector<std::string> lines; int errorLine {0}; bool fromError {false}; };
    void codeLayoutRefresh();
    int codeVisibleLines() const { return 17; }
    int codeMaxScroll() const;
    void jumpTo(const std::string& needle);
    int codeMaxHScroll() const { std::size_t m = 0; for (const auto& l : srcLines_) m = std::max(m, l.size()); return std::max(0, int(m) - 44); }
    void highlight(const std::string& line, std::uint8_t* col) const;
    bool codeClick(int x, int y, bool dbl);
    std::string paramValueText(const std::string& line);
    ui::Rect codeArea() const { return {8, 44, 304, 158}; }

    ParamPort& port_;
    int page_ {kCarts};
    int slot_ {0};
    double now_ {0}, bootT0_ {-1};
    bool bootActive_ {false};
    bool dirty_ {true};
    std::vector<ui::Ctl> ctls_;
    std::vector<ui::Ctl> chromeCtls_;            // the title bar and the tabs: on every page
    std::uint64_t layoutKey_ {~0ull};
    int hover_ {-1}, hoverChrome_ {-1}, focus_ {-1};
    // a drag in progress
    int drag_ {-1}, dragY_ {0}, dragX_ {0};
    double dragStart_ {0};
    bool dragIsChrome_ {false};
    std::string help_;
    std::string toast_; double toastUntil_ {0};
    // what was last drawn, so animating() knows whether anything changed
    std::uint64_t drawnSig_[2] {0, 0};
    std::uint64_t drawnStamp_[2] {0, 0};
    int drawnMeter_ {-1}, drawnMeterIn_ {-1}, drawnGr_ {-1};
    int drawnQuant_ {-1};
    bool autoActive_ {false};
    // curves
    CurveData curve_[2];
    std::uint64_t curveSig_[2] {~0ull, ~0ull};
    double curveAt_[2] {-1, -1};
    bool curvePending_ {false};
    // presets
    bool presetsOpen_ {false};
    std::vector<Preset> user_;
    int userPage_ {0};
    int hoverRow_ {-1};
    // the code page
    int scroll_ {0}, hscroll_ {0};
    std::uint64_t codeStamp_ {~0ull};
    ScriptInfo info_;
    std::vector<std::string> srcLines_;
    int hotLine_ {-1};
    bool codeInit_ {false};
};

} // namespace fp
