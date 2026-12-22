// shell_view.hpp - the editor window shared by every plugin built on the shell: the IPlugView a host embeds,
// scaling in whole steps, the 60 Hz tick, and the routing of mouse and keys to the plugin's Screen. The platform
// part (Win32, Cocoa, X11) sits behind Backend; the plugin's own screens sit behind Screen.
#pragma once

#include "shell_canvas.hpp"
#include "shell_view_test.hpp"
#include "vst3_view_abi.hpp"

#include <atomic>
#include <chrono>
#include <memory>

namespace shell {

using namespace Steinberg;

// What a plugin draws and reacts to. All calls come from the host's UI thread.
class Screen {
public:
    virtual ~Screen() = default;
    virtual void draw(Canvas& c, double seconds) = 0;
    virtual void clock(double seconds) { (void)seconds; }        // the window's time, told before animating() is asked
    virtual bool animating() { return false; }                   // true: redraw on every tick
    enum Button { kLeft = 1, kRight = 2, kMiddle = 4 };
    enum Mods { kShift = 1, kCtrl = 2, kAlt = 4 };               // kCtrl is Command on a Mac
    virtual void mouseMove(int x, int y, int buttons, int mods) { (void)x; (void)y; (void)buttons; (void)mods; }
    virtual void mouseDown(int x, int y, int button, int mods, bool doubleClick) { (void)x; (void)y; (void)button; (void)mods; (void)doubleClick; }
    virtual void mouseUp(int x, int y, int button, int mods) { (void)x; (void)y; (void)button; (void)mods; }
    virtual void wheel(int x, int y, float notches, int mods) { (void)x; (void)y; (void)notches; (void)mods; }
    // Return true when the key was used; everything else (above all the space bar) goes back to the host.
    virtual bool key(int virtualKey, char16 ch, int mods, bool down) { (void)virtualKey; (void)ch; (void)mods; (void)down; return false; }
    virtual void pointerLeft() {}
    // The window closed in the middle of something (a drag): every open edit must be ended.
    virtual void closing() {}
};

class ShellView;

// The platform half. Created by makeBackend() for the platform the plugin was built for.
class Backend {
public:
    virtual ~Backend() = default;
    virtual bool attach(void* parent, ShellView& view, int widthUnits, int heightUnits) = 0;
    virtual void detach() = 0;
    virtual void resize(int widthUnits, int heightUnits) = 0;
    virtual void present(const std::uint32_t* pixels, int widthPx, int heightPx) = 0;
    virtual double backingScale() const { return 1.0; }          // device pixels per view unit
    virtual void setFrame(IPlugFrame*) {}                        // X11 finds the host's run loop through it
};
std::unique_ptr<Backend> makeBackend();
const char* platformTypeName();                                  // "HWND", "NSView" or "X11EmbedWindowID"

class ShellView final : public IPlugView, public IPlugViewContentScaleSupport, public IShellViewTest {
public:
    explicit ShellView(std::unique_ptr<Screen> screen);
    ~ShellView();

    // FUnknown
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override;
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override { const uint32 r = --refs_; if (r == 0) delete this; return r; }

    // IPlugView
    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override;
    tresult PLUGIN_API attached(void* parent, FIDString type) override;
    tresult PLUGIN_API removed() override;
    tresult PLUGIN_API onWheel(float distance) override;
    tresult PLUGIN_API onKeyDown(char16 key, int16 keyCode, int16 modifiers) override;
    tresult PLUGIN_API onKeyUp(char16 key, int16 keyCode, int16 modifiers) override;
    tresult PLUGIN_API getSize(ViewRect* size) override;
    tresult PLUGIN_API onSize(ViewRect* newSize) override;
    tresult PLUGIN_API onFocus(TBool state) override;
    tresult PLUGIN_API setFrame(IPlugFrame* frame) override;
    tresult PLUGIN_API canResize() override;
    tresult PLUGIN_API checkSizeConstraint(ViewRect* rect) override;
    // IPlugViewContentScaleSupport
    tresult PLUGIN_API setContentScaleFactor(float factor) override;
    // IShellViewTest
    tresult PLUGIN_API snapshot(std::uint32_t* rgb, int32 capacityPixels, int32* width, int32* height) override;
    tresult PLUGIN_API renderNow() override;
    int32 PLUGIN_API frames() override { return frames_; }
    int32 PLUGIN_API pixelSize() override { return pixel_; }
    // keep an object (the plugin whose parameters the screen edits) alive as long as this view lives
    void hold(FUnknown* u) { if (u) u->addRef(); held_ = u; }
    int32 PLUGIN_API liveViews() override;
    int32 PLUGIN_API liveBackends() override;
    tresult PLUGIN_API setFixedTime(double seconds) override { fixedT_ = seconds; dirty_ = true; return kResultOk; }

    // From the backend (host UI thread). Coordinates are in view units.
    void tick();                                                 // ~60 Hz
    void expose() { dirty_ = true; }
    void mouseMove(int x, int y, int buttons, int mods);
    void mouseDown(int x, int y, int button, int mods, bool doubleClick);
    void mouseUp(int x, int y, int button, int mods);
    void wheelAt(int x, int y, float notches, int mods);
    void pointerLeft();
    bool attachedNow() const { return attached_; }

private:
    int canvasX(int x) const { return x / pixel_; }
    void applyPixelSize(int px, bool askHost);
    void render();

    std::atomic<uint32> refs_ {1};
    FUnknown* held_ {nullptr};
    std::unique_ptr<Screen> screen_;
    std::unique_ptr<Backend> backend_;
    IPlugFrame* frame_ {nullptr};
    Canvas canvas_;
    std::vector<std::uint32_t> frame32_;
    int pixel_ {2};                  // view units per canvas pixel
    int renderScale_ {2};            // device pixels per canvas pixel
    bool attached_ {false};
    bool dirty_ {true};
    bool pointerInside_ {false};
    int lastX_ {-1}, lastY_ {-1};
    int frames_ {0};
    std::chrono::steady_clock::time_point t0_;
    bool inResize_ {false};
    double fixedT_ {-1.0};
};

} // namespace shell
