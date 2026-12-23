// hb_handler2.hpp - IComponentHandler2, the one host interface a project needs beyond the ABI header: setDirty. Shared by the plugin and the test host.
#pragma once

#include "vst3_view_abi.hpp"

namespace Steinberg {
// IComponentHandler2: the one extra method set a host needs to know the project changed (the ABI header stops at IComponentHandler)
class IComponentHandler2 : public FUnknown {
public:
    virtual tresult PLUGIN_API setDirty(TBool state) = 0;
    virtual tresult PLUGIN_API requestOpenEditor(FIDString name) = 0;
    virtual tresult PLUGIN_API startGroupEdit() = 0;
    virtual tresult PLUGIN_API finishGroupEdit() = 0;
    static inline constexpr FUID iid {0xF040B4B3, 0xA36045EC, 0xABCDC045, 0xB4D5A2CC};
};
}
