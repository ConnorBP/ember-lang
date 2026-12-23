// shell_view_test.hpp - a private interface of the editor view, for the test host only: the picture of the last
// frame without any screen capture, and a frame counter.
#pragma once

#include "vst3_view_abi.hpp"

namespace shell {

using namespace Steinberg;

// Private interface for the test host: the picture of the last frame, without any screen capture.
class IShellViewTest : public FUnknown {
public:
    virtual tresult PLUGIN_API snapshot(std::uint32_t* rgb, int32 capacityPixels, int32* width, int32* height) = 0;
    virtual tresult PLUGIN_API renderNow() = 0;
    virtual int32 PLUGIN_API frames() = 0;
    virtual int32 PLUGIN_API pixelSize() = 0;
    virtual int32 PLUGIN_API liveViews() = 0;      // editor views alive in this module, this one included
    virtual int32 PLUGIN_API liveBackends() = 0;   // of them, the ones with a native window
    virtual tresult PLUGIN_API setFixedTime(double seconds) = 0;   // draw as if this many seconds had passed since the window opened (< 0: back to the clock)
    static inline constexpr FUID iid {0x43494E44, 0x45524258, 0x56494557, 0x54455354};   // "CINDERBX VIEWTEST"
};

} // namespace shell
