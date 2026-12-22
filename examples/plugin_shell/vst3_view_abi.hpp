// vst3_view_abi.hpp - the window side of the VST3 interface (IPlugView and its helpers), written for this
// repository from the public interface documentation. It extends vst3_abi.hpp, which has no window interfaces.
//
// The danger here is the method order and the ids: a wrong constant is wrong in our own tests too, because they
// use this header. Steinberg's validator and pluginval (CI) are the outside check.
#pragma once

#include "vst3_abi.hpp"

namespace Steinberg {

struct ViewRect {
    int32 left {0};
    int32 top {0};
    int32 right {0};
    int32 bottom {0};
    int32 getWidth() const { return right - left; }
    int32 getHeight() const { return bottom - top; }
};

namespace kPlatformType {
inline constexpr CString HWND = "HWND";
inline constexpr CString NSView = "NSView";
inline constexpr CString X11EmbedWindowID = "X11EmbedWindowID";
}

// IPlugView::onKeyDown / onKeyUp modifiers and virtual key codes.
namespace KeyModifier {
enum : int16 { kShift = 1 << 0, kAlternate = 1 << 1, kCommand = 1 << 2, kControl = 1 << 3 };
}
namespace VirtualKey {
enum : int16 {
    KEY_BACK = 1, KEY_TAB, KEY_CLEAR, KEY_RETURN, KEY_PAUSE, KEY_ESCAPE, KEY_SPACE, KEY_NEXT, KEY_END, KEY_HOME,
    KEY_LEFT, KEY_UP, KEY_RIGHT, KEY_DOWN, KEY_PAGEUP, KEY_PAGEDOWN, KEY_SELECT, KEY_PRINT, KEY_ENTER, KEY_SNAPSHOT,
    KEY_INSERT, KEY_DELETE, KEY_HELP,
};
}

// Which parts of ProcessContext the plugin reads (mandatory since VST3 3.7). An effect that needs no time information says 0.
class IProcessContextRequirements : public FUnknown {
public:
    enum Flags : uint32 {
        kNeedSystemTime = 1 << 0, kNeedContinousTimeSamples = 1 << 1, kNeedProjectTimeMusic = 1 << 2, kNeedBarPositionMusic = 1 << 3,
        kNeedCycleMusic = 1 << 4, kNeedSamplesToNextClock = 1 << 5, kNeedTempo = 1 << 6, kNeedTimeSignature = 1 << 7,
        kNeedChord = 1 << 8, kNeedFrameRate = 1 << 9, kNeedTransportState = 1 << 10
    };
    virtual uint32 PLUGIN_API getProcessContextRequirements() = 0;
    static inline constexpr FUID iid {0x2A654303, 0xEF764E3D, 0x95B5FE83, 0x730EF6D0};
};

class IPlugFrame;

// The 12 methods, in this order.
class IPlugView : public FUnknown {
public:
    virtual tresult PLUGIN_API isPlatformTypeSupported(FIDString type) = 0;
    virtual tresult PLUGIN_API attached(void* parent, FIDString type) = 0;
    virtual tresult PLUGIN_API removed() = 0;
    virtual tresult PLUGIN_API onWheel(float distance) = 0;
    virtual tresult PLUGIN_API onKeyDown(char16 key, int16 keyCode, int16 modifiers) = 0;
    virtual tresult PLUGIN_API onKeyUp(char16 key, int16 keyCode, int16 modifiers) = 0;
    virtual tresult PLUGIN_API getSize(ViewRect* size) = 0;
    virtual tresult PLUGIN_API onSize(ViewRect* newSize) = 0;
    virtual tresult PLUGIN_API onFocus(TBool state) = 0;
    virtual tresult PLUGIN_API setFrame(IPlugFrame* frame) = 0;
    virtual tresult PLUGIN_API canResize() = 0;
    virtual tresult PLUGIN_API checkSizeConstraint(ViewRect* rect) = 0;

    static inline constexpr FUID iid {0x5BC32507, 0xD06049EA, 0xA6151B52, 0x2B755B29};
};

class IPlugFrame : public FUnknown {
public:
    virtual tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* newSize) = 0;

    static inline constexpr FUID iid {0x367FAF01, 0xAFA94693, 0x8D4DA2A0, 0xED0882A3};
};

class IPlugViewContentScaleSupport : public FUnknown {
public:
    virtual tresult PLUGIN_API setContentScaleFactor(float factor) = 0;

    static inline constexpr FUID iid {0x65ED9690, 0x8AC44525, 0x8AADEF7A, 0x72EA703F};
};

// Linux: the host's run loop (file descriptors and timers).
namespace Linux {
using FileDescriptor = int;
using TimerInterval = uint64;

class IEventHandler : public FUnknown {
public:
    virtual void PLUGIN_API onFDIsSet(FileDescriptor fd) = 0;
    static inline constexpr FUID iid {0x561E65C9, 0x13A0496F, 0x813A2C35, 0x654D7983};
};

class ITimerHandler : public FUnknown {
public:
    virtual void PLUGIN_API onTimer() = 0;
    static inline constexpr FUID iid {0x10BDD94F, 0x41424774, 0x821FAD8F, 0xECA72CA9};
};

class IRunLoop : public FUnknown {
public:
    virtual tresult PLUGIN_API registerEventHandler(IEventHandler* handler, FileDescriptor fd) = 0;
    virtual tresult PLUGIN_API unregisterEventHandler(IEventHandler* handler) = 0;
    virtual tresult PLUGIN_API registerTimer(ITimerHandler* handler, TimerInterval milliseconds) = 0;
    virtual tresult PLUGIN_API unregisterTimer(ITimerHandler* handler) = 0;
    static inline constexpr FUID iid {0x18C35366, 0x97764F1A, 0x9C5B8385, 0x7A871389};
};
} // namespace Linux

namespace Vst {
// IComponentHandler::restartComponent flags.
enum RestartFlags : int32 {
    kReloadComponent = 1 << 0,
    kIoChanged = 1 << 1,
    kParamValuesChanged = 1 << 2,
    kLatencyChanged = 1 << 3,
    kParamTitlesChanged = 1 << 4,
    kMidiCCAssignmentChanged = 1 << 5,
    kNoteExpressionChanged = 1 << 6,
    kIoTitlesChanged = 1 << 7,
    kPrefetchableSupportChanged = 1 << 8,
    kRoutingInfoChanged = 1 << 9,
};
// getTailSamples()
inline constexpr uint32 kInfiniteTail = 0xFFFFFFFFu;
// kSpeaker names used in bus arrangements
} // namespace Vst

} // namespace Steinberg
