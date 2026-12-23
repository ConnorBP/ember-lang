// filter_test_iface.hpp - a private interface of the plugin object for the test host. A host never asks for it. It lets the
// tests move the player's folder, catch "open in my editor" instead of starting one, speed up the file watcher, and read
// the state of the own-script machinery without a window.
#pragma once

#include "vst3_abi.hpp"

#include <cstdint>

namespace fp {

using namespace Steinberg;

class ICinderTest : public FUnknown {
public:
    virtual tresult PLUGIN_API setFolder(const char* folder) = 0;                    // instead of ~/Music/Cinderbox
    virtual tresult PLUGIN_API setLauncherLog(const char* file) = 0;                 // editor launches are written here, not run
    virtual tresult PLUGIN_API setPollMs(int32 ms) = 0;
    virtual tresult PLUGIN_API attachScript(int32 slot, const char* path) = 0;       // as if the player had picked this file
    virtual tresult PLUGIN_API doAction(int32 action, int32 slot) = 0;               // a ScriptAction value
    virtual tresult PLUGIN_API waitScripts(int32 timeoutMs) = 0;                     // two full watcher passes have run
    virtual int32 PLUGIN_API scriptState(int32 slot) = 0;                            // ScriptInfo::State
    virtual int64 PLUGIN_API scriptVersion(int32 slot) = 0;
    virtual int32 PLUGIN_API scriptErrorLine(int32 slot) = 0;
    virtual tresult PLUGIN_API scriptMessage(int32 slot, char* out, int32 cap) = 0;
    virtual tresult PLUGIN_API scriptPath(int32 slot, char* out, int32 cap) = 0;
    virtual double PLUGIN_API scriptCost(int32 slot) = 0;                            // budget units per sample in the trial
    virtual int32 PLUGIN_API scriptLatency(int32 slot) = 0;                          // what the playing copy reports
    virtual int64 PLUGIN_API scriptCompiles() = 0;
    virtual int64 PLUGIN_API scriptRetired() = 0;
    virtual int64 PLUGIN_API scriptRejected() = 0;
    virtual int64 PLUGIN_API engineTraps() = 0;
    virtual tresult PLUGIN_API scriptSource(int32 slot, char* out, int32 cap) = 0;   // what plays (the project's copy)
    virtual int32 PLUGIN_API ownScriptWorkerRunning() = 0;                           // 1 once a worker thread exists
    virtual double PLUGIN_API scriptLoad(int32 slot) = 0;                            // time of the best trial block / the time it lasts
    static inline constexpr FUID iid {0x43494E44, 0x45524258, 0x54455354, 0x53435250};   // "CINDERBX TESTSCRP"
};

} // namespace fp
