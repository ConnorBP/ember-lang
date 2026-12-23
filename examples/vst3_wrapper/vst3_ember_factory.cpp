#include "safety.hpp"
#include "vst3_ember_processor.h"

#ifdef EMBER_USE_EXTERNAL_VST3_SDK
#include "public.sdk/source/main/pluginfactory.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

BEGIN_FACTORY_DEF("Ember", "https://github.com/", "")

DEF_CLASS2(INLINE_UID_FROM_FUID(EmberVst3::kProcessorUID),
           PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Ember DSP",
           0, // combined processor/controller; not distributable
           PlugType::kFx,
           "1.0.0",
           kVstVersionString,
           EmberVst3::EmberProcessor::createInstance)

END_FACTORY
#else

#include <cstring>
#include <mutex>

namespace {

void copyTrunc(char* dst, std::size_t cap, const char* src) noexcept {
    if (!dst || cap == 0) return;
    std::memset(dst, 0, cap);
    if (!src) return;
    std::size_t n = std::strlen(src);
    if (n >= cap) n = cap - 1;
    std::memcpy(dst, src, n);
}

} // namespace

SMTG_EXPORT_SYMBOL Steinberg::IPluginFactory* PLUGIN_API GetPluginFactory() {
    ember::safety::disable_memory_failsafe();   // never judge or abort the host process
    Steinberg::PFactoryInfo factoryInfo {};
    copyTrunc(factoryInfo.vendor, sizeof(factoryInfo.vendor), "Ember");
    copyTrunc(factoryInfo.url, sizeof(factoryInfo.url), "https://github.com/");
    copyTrunc(factoryInfo.email, sizeof(factoryInfo.email), "");
    factoryInfo.flags = Steinberg::PFactoryInfo::kUnicode;

    auto* factory = new Steinberg::CPluginFactory(factoryInfo);

    Steinberg::PClassInfo2 cls {};
    std::memcpy(cls.cid, EmberVst3::kProcessorUID.toTUID(), 16);
    cls.cardinality = Steinberg::PClassInfo::kManyInstances;
    copyTrunc(cls.category, sizeof(cls.category), Steinberg::Vst::kVstAudioEffectClass);
    copyTrunc(cls.name, sizeof(cls.name), "Ember DSP");
    cls.classFlags = 0;
    copyTrunc(cls.subCategories, sizeof(cls.subCategories), Steinberg::Vst::PlugType::kFx);
    copyTrunc(cls.vendor, sizeof(cls.vendor), "Ember");
    copyTrunc(cls.version, sizeof(cls.version), "1.0.0");
    copyTrunc(cls.sdkVersion, sizeof(cls.sdkVersion), Steinberg::Vst::kVstVersionString);

    factory->registerClass(cls, EmberVst3::EmberProcessor::createInstance);
    return factory;
}

#endif
