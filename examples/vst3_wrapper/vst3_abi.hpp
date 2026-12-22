// vst3_abi.hpp — Self-contained MIT-compatible VST3 COM ABI definitions and
// minimal SingleComponentEffect / hosting helpers.
//
// Matches Steinberg VST3 3.8.0 (MIT) binary COM ABI layouts, IIDs, calling
// conventions, and shared-library entry points across Linux x64, Windows x64,
// and macOS ARM64 without requiring an external thirdparty/vst3sdk submodule.
// When EMBER_USE_EXTERNAL_VST3_SDK is defined (via -DEMBER_VST3_SDK_DIR=...),
// delegates directly to the external SDK headers.
#pragma once

#ifdef EMBER_USE_EXTERNAL_VST3_SDK
#include "base/source/fstreamer.h"
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstnoteexpression.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/vstparameters.h"
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#else

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef PLUGIN_API
#define PLUGIN_API __stdcall
#endif
#ifndef SMTG_EXPORT_SYMBOL
#define SMTG_EXPORT_SYMBOL extern "C" __declspec(dllexport)
#endif
#else
#ifndef PLUGIN_API
#define PLUGIN_API
#endif
#ifndef SMTG_EXPORT_SYMBOL
#define SMTG_EXPORT_SYMBOL extern "C" __attribute__((visibility("default")))
#endif
#endif

#ifndef STR16
#define STR16(x) u##x
#endif

namespace Steinberg {

using int8 = std::int8_t;
using uint8 = std::uint8_t;
using int16 = std::int16_t;
using uint16 = std::uint16_t;
using int32 = std::int32_t;
using uint32 = std::uint32_t;
using int64 = std::int64_t;
using uint64 = std::uint64_t;
using TBool = uint8;
using char8 = char;
using char16 = char16_t;
using tchar = char16;
using CString = const char8*;
using String128 = char16[128];
using FIDString = const char8*;
using tresult = int32;
using TUID = char[16];

inline constexpr uint32 kMaxInt32u = 0xFFFFFFFFu;
inline constexpr int32 kLittleEndian = 0;
inline constexpr int32 kBigEndian = 1;

// Result codes. On Windows the host expects the COM HRESULT values; everywhere else the small numbers.
// (A host that tests for failure the Windows way reads 2 or 3 as success, so this must follow the platform.)
#if defined(_WIN32)
enum : tresult {
    kNoInterface = static_cast<tresult>(0x80004002),        // E_NOINTERFACE
    kResultOk = 0,                                          // S_OK
    kResultTrue = kResultOk,
    kResultFalse = 1,                                       // S_FALSE
    kInvalidArgument = static_cast<tresult>(0x80070057),    // E_INVALIDARG
    kNotImplemented = static_cast<tresult>(0x80004001),     // E_NOTIMPL
    kInternalError = static_cast<tresult>(0x80004005),      // E_FAIL
    kNotInitialized = static_cast<tresult>(0x8000FFFF),     // E_UNEXPECTED
    kOutOfMemory = static_cast<tresult>(0x8007000E),        // E_OUTOFMEMORY
};
#else
enum : tresult {
    kNoInterface = -1,
    kResultOk = 0,
    kResultTrue = kResultOk,
    kResultFalse = 1,
    kInvalidArgument = 2,
    kNotImplemented = 3,
    kInternalError = 4,
    kNotInitialized = 5,
    kOutOfMemory = 6,
};
#endif

struct FUID {
    TUID data {};

    constexpr FUID() = default;
    constexpr FUID(uint32 l1, uint32 l2, uint32 l3, uint32 l4) {
#if defined(_WIN32)
        // COM mixed-endian layout on Windows
        data[0]  = static_cast<char>((l1 >> 0) & 0xFF);
        data[1]  = static_cast<char>((l1 >> 8) & 0xFF);
        data[2]  = static_cast<char>((l1 >> 16) & 0xFF);
        data[3]  = static_cast<char>((l1 >> 24) & 0xFF);
        data[4]  = static_cast<char>((l2 >> 16) & 0xFF);
        data[5]  = static_cast<char>((l2 >> 24) & 0xFF);
        data[6]  = static_cast<char>((l2 >> 0) & 0xFF);
        data[7]  = static_cast<char>((l2 >> 8) & 0xFF);
        data[8]  = static_cast<char>((l3 >> 24) & 0xFF);
        data[9]  = static_cast<char>((l3 >> 16) & 0xFF);
        data[10] = static_cast<char>((l3 >> 8) & 0xFF);
        data[11] = static_cast<char>((l3 >> 0) & 0xFF);
        data[12] = static_cast<char>((l4 >> 24) & 0xFF);
        data[13] = static_cast<char>((l4 >> 16) & 0xFF);
        data[14] = static_cast<char>((l4 >> 8) & 0xFF);
        data[15] = static_cast<char>((l4 >> 0) & 0xFF);
#else
        // Big-endian 4x32 layout on Linux/macOS (matching Steinberg COM_COMPATIBLE=0)
        data[0]  = static_cast<char>((l1 >> 24) & 0xFF);
        data[1]  = static_cast<char>((l1 >> 16) & 0xFF);
        data[2]  = static_cast<char>((l1 >> 8) & 0xFF);
        data[3]  = static_cast<char>((l1 >> 0) & 0xFF);
        data[4]  = static_cast<char>((l2 >> 24) & 0xFF);
        data[5]  = static_cast<char>((l2 >> 16) & 0xFF);
        data[6]  = static_cast<char>((l2 >> 8) & 0xFF);
        data[7]  = static_cast<char>((l2 >> 0) & 0xFF);
        data[8]  = static_cast<char>((l3 >> 24) & 0xFF);
        data[9]  = static_cast<char>((l3 >> 16) & 0xFF);
        data[10] = static_cast<char>((l3 >> 8) & 0xFF);
        data[11] = static_cast<char>((l3 >> 0) & 0xFF);
        data[12] = static_cast<char>((l4 >> 24) & 0xFF);
        data[13] = static_cast<char>((l4 >> 16) & 0xFF);
        data[14] = static_cast<char>((l4 >> 8) & 0xFF);
        data[15] = static_cast<char>((l4 >> 0) & 0xFF);
#endif
    }

    const char* toTUID() const noexcept { return data; }
    bool operator==(const FUID& other) const noexcept {
        return std::memcmp(data, other.data, 16) == 0;
    }
};

inline bool iidEqual(const TUID a, const TUID b) noexcept {
    return a && b && std::memcmp(a, b, 16) == 0;
}

inline void copyString128(String128 dst, const char16* src) noexcept {
    std::memset(dst, 0, sizeof(String128));
    if (!src) return;
    std::size_t i = 0;
    while (i < 127 && src[i] != 0) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

inline void copyAsciiToString128(String128 dst, const char* src) noexcept {
    std::memset(dst, 0, sizeof(String128));
    if (!src) return;
    std::size_t i = 0;
    while (i < 127 && src[i] != '\0') {
        dst[i] = static_cast<char16>(static_cast<unsigned char>(src[i]));
        ++i;
    }
    dst[i] = 0;
}

// ============================================================================
// Core COM interfaces (strict vtable order; NO virtual destructors in ABI!)
// ============================================================================

class FUnknown {
public:
    virtual tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) = 0;
    virtual uint32 PLUGIN_API addRef() = 0;
    virtual uint32 PLUGIN_API release() = 0;

    static inline constexpr FUID iid {0x00000000, 0x00000000, 0xC0000000, 0x00000046};
};

class IPluginBase : public FUnknown {
public:
    virtual tresult PLUGIN_API initialize(FUnknown* context) = 0;
    virtual tresult PLUGIN_API terminate() = 0;

    static inline constexpr FUID iid {0x22888DDB, 0x156E45AE, 0x8358B348, 0x08190625};
};

struct PFactoryInfo {
    enum FactoryFlags {
        kNoFlags = 0,
        kClassesDiscardable = 1 << 0,
        kLicenseCheck = 1 << 1,
        kComponentNonDiscardable = 1 << 3,
        kUnicode = 1 << 4,
    };
    char8 vendor[64] {};
    char8 url[256] {};
    char8 email[128] {};
    int32 flags {kUnicode};
};

struct PClassInfo {
    enum ClassCardinality { kManyInstances = 0x7FFFFFFF };
    TUID cid {};
    int32 cardinality {kManyInstances};
    char8 category[32] {};
    char8 name[64] {};
};

struct PClassInfo2 {
    TUID cid {};
    int32 cardinality {PClassInfo::kManyInstances};
    char8 category[32] {};
    char8 name[64] {};
    uint32 classFlags {0};
    char8 subCategories[128] {};
    char8 vendor[64] {};
    char8 version[64] {};
    char8 sdkVersion[64] {};
};

class IPluginFactory : public FUnknown {
public:
    virtual tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) = 0;
    virtual int32 PLUGIN_API countClasses() = 0;
    virtual tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) = 0;
    virtual tresult PLUGIN_API createInstance(FIDString cid, FIDString _iid, void** obj) = 0;

    static inline constexpr FUID iid {0x7A4D811C, 0x52114A1F, 0xAED9D2EE, 0x0B43BF9F};
};

class IPluginFactory2 : public IPluginFactory {
public:
    virtual tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) = 0;

    static inline constexpr FUID iid {0x0007B650, 0xF24B4C0B, 0xA464EDB9, 0xF00B2ABB};
};

class IBStream : public FUnknown {
public:
    enum IStreamSeekMode { kIBSeekSet = 0, kIBSeekCur, kIBSeekEnd };
    virtual tresult PLUGIN_API read(void* buffer, int32 numBytes, int32* numBytesRead = nullptr) = 0;
    virtual tresult PLUGIN_API write(void* buffer, int32 numBytes, int32* numBytesWritten = nullptr) = 0;
    virtual tresult PLUGIN_API seek(int64 pos, int32 mode, int64* result = nullptr) = 0;
    virtual tresult PLUGIN_API tell(int64* pos) = 0;

    static inline constexpr FUID iid {0xC3BF6EA2, 0x30994EF5, 0x9B6BF990, 0x1EE33E9B};
};

// Little-endian binary stream helper matching Steinberg::IBStreamer.
class IBStreamer {
public:
    IBStreamer(IBStream* stream, int32 byteOrder = kLittleEndian)
        : stream_(stream), byteOrder_(byteOrder) {}

    bool writeInt32(int32 value) { return writeRaw(&value, sizeof(value)) == sizeof(value); }
    bool writeInt32u(uint32 value) { return writeRaw(&value, sizeof(value)) == sizeof(value); }
    bool writeInt64(int64 value) { return writeRaw(&value, sizeof(value)) == sizeof(value); }
    bool writeFloat(float value) { return writeRaw(&value, sizeof(value)) == sizeof(value); }

    bool readInt32(int32& value) { return readRaw(&value, sizeof(value)) == sizeof(value); }
    bool readInt32u(uint32& value) { return readRaw(&value, sizeof(value)) == sizeof(value); }
    bool readInt64(int64& value) { return readRaw(&value, sizeof(value)) == sizeof(value); }
    bool readFloat(float& value) { return readRaw(&value, sizeof(value)) == sizeof(value); }

    int64 writeRaw(const void* ptr, int64 size) {
        if (!stream_ || size < 0) return 0;
        if (size == 0) return 0;
        int32 written = 0;
        if (stream_->write(const_cast<void*>(ptr), static_cast<int32>(size), &written) != kResultOk)
            return 0;
        return written;
    }

    int64 readRaw(void* ptr, int64 size) {
        if (!stream_ || size < 0) return 0;
        if (size == 0) return 0;
        int32 readBytes = 0;
        if (stream_->read(ptr, static_cast<int32>(size), &readBytes) != kResultOk)
            return 0;
        return readBytes;
    }

private:
    IBStream* stream_ {nullptr};
    int32 byteOrder_ {kLittleEndian};
};

class MemoryStream final : public IBStream {
public:
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(_iid, FUnknown::iid.data) || iidEqual(_iid, IBStream::iid.data)) {
            addRef();
            *obj = static_cast<IBStream*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount_; }
    uint32 PLUGIN_API release() override {
        const uint32 r = --refCount_;
        if (r == 0) delete this;
        return r;
    }
    tresult PLUGIN_API read(void* buffer, int32 numBytes, int32* numBytesRead) override {
        if (!buffer || numBytes < 0) return kInvalidArgument;
        const std::size_t avail = pos_ < bytes_.size() ? bytes_.size() - pos_ : 0;
        const std::size_t count = std::min<std::size_t>(avail, static_cast<std::size_t>(numBytes));
        if (count > 0) std::memcpy(buffer, bytes_.data() + pos_, count);
        pos_ += count;
        if (numBytesRead) *numBytesRead = static_cast<int32>(count);
        return kResultOk;
    }
    tresult PLUGIN_API write(void* buffer, int32 numBytes, int32* numBytesWritten) override {
        if (!buffer || numBytes < 0) return kInvalidArgument;
        const std::size_t n = static_cast<std::size_t>(numBytes);
        if (pos_ + n > bytes_.size()) bytes_.resize(pos_ + n);
        if (n > 0) std::memcpy(bytes_.data() + pos_, buffer, n);
        pos_ += n;
        if (numBytesWritten) *numBytesWritten = numBytes;
        return kResultOk;
    }
    tresult PLUGIN_API seek(int64 pos, int32 mode, int64* result) override {
        int64 target = 0;
        if (mode == kIBSeekSet) target = pos;
        else if (mode == kIBSeekCur) target = static_cast<int64>(pos_) + pos;
        else if (mode == kIBSeekEnd) target = static_cast<int64>(bytes_.size()) + pos;
        else return kInvalidArgument;
        if (target < 0) target = 0;
        pos_ = static_cast<std::size_t>(target);
        if (result) *result = static_cast<int64>(pos_);
        return kResultOk;
    }
    tresult PLUGIN_API tell(int64* pos) override {
        if (!pos) return kInvalidArgument;
        *pos = static_cast<int64>(pos_);
        return kResultOk;
    }

    const std::vector<uint8>& data() const noexcept { return bytes_; }
    void rewind() noexcept { pos_ = 0; }
    void setData(std::vector<uint8> data) { bytes_ = std::move(data); pos_ = 0; }

private:
    std::atomic<uint32> refCount_ {1};
    std::vector<uint8> bytes_;
    std::size_t pos_ {0};
};

class IPlugView;

namespace Vst {

inline constexpr CString kVstAudioEffectClass = "Audio Module Class";
inline constexpr CString kVstVersionString = "VST 3.8.0";

namespace PlugType {
inline constexpr CString kFx = "Fx";
inline constexpr CString kInstrumentSynth = "Instrument|Synth";
}

using ParamID = uint32;
using ParamValue = double;
using Sample32 = float;
using Sample64 = double;
using SampleRate = double;
using SpeakerArrangement = uint64;
using MediaType = int32;
using BusDirection = int32;
using BusType = int32;
using IoMode = int32;
using TSamples = int64;
using TQuarterNotes = double;
using NoteExpressionTypeID = uint32;
using NoteExpressionValue = double;

namespace SpeakerArr {
inline constexpr SpeakerArrangement kEmpty = 0;
inline constexpr SpeakerArrangement kMono = 1ULL << 19;
inline constexpr SpeakerArrangement kStereo = (1ULL << 0) | (1ULL << 1);
}

enum MediaTypes { kAudio = 0, kEvent, kNumMediaTypes };
enum BusDirections { kInput = 0, kOutput };
enum BusTypes { kMain = 0, kAux };
enum SymbolicSampleSizes { kSample32 = 0, kSample64 };
enum ProcessModes { kRealtime = 0, kPrefetch, kOffline };

struct BusInfo {
    MediaType mediaType {kAudio};
    BusDirection direction {kInput};
    int32 channelCount {0};
    String128 name {};
    BusType busType {kMain};
    uint32 flags {0};
    enum BusFlags { kDefaultActive = 1 << 0 };
};

struct RoutingInfo {
    MediaType mediaType {kAudio};
    int32 busIndex {0};
    int32 channel {0};
};

struct ProcessSetup {
    int32 processMode {kRealtime};
    int32 symbolicSampleSize {kSample32};
    int32 maxSamplesPerBlock {0};
    SampleRate sampleRate {48000.0};
};

struct AudioBusBuffers {
    int32 numChannels {0};
    uint64 silenceFlags {0};
    union {
        Sample32** channelBuffers32 {nullptr};
        Sample64** channelBuffers64;
    };
};

struct ProcessContext {
    enum StatesAndFlags : uint32 {
        kPlaying = 1 << 1,
        kCycleActive = 1 << 2,
        kRecording = 1 << 3,
        kSystemTimeValid = 1 << 8,
        kContTimeValid = 1 << 17,
        kProjectTimeMusicValid = 1 << 9,
        kBarPositionValid = 1 << 11,
        kCycleValid = 1 << 12,
        kTempoValid = 1 << 10,
        kTimeSigValid = 1 << 13,
        kClockValid = 1 << 15,
    };
    uint32 state {0};
    double sampleRate {48000.0};
    TSamples projectTimeSamples {0};
    int64 systemTime {0};
    TSamples continousTimeSamples {0};
    TQuarterNotes projectTimeMusic {0.0};
    TQuarterNotes barPositionMusic {0.0};
    TQuarterNotes cycleStartMusic {0.0};
    TQuarterNotes cycleEndMusic {0.0};
    double tempo {120.0};
    int32 timeSigNumerator {4};
    int32 timeSigDenominator {4};
    // struct Chord (keyNote, rootNote, chordMask), smpteOffsetSubframes and struct FrameRate sit between the time
    // signature and samplesToNextClock; without them the last field reads the wrong bytes.
    uint8 chordKeyNote {0};
    uint8 chordRootNote {0};
    int16 chordMask {0};
    int32 smpteOffsetSubframes {0};
    uint32 framesPerSecond {0};
    uint32 frameRateFlags {0};
    int32 samplesToNextClock {0};
};

struct NoteOnEvent {
    int16 channel {0};
    int16 pitch {0};
    float tuning {0.0f};
    float velocity {0.0f};
    int32 length {0};
    int32 noteId {-1};
};

struct NoteOffEvent {
    int16 channel {0};
    int16 pitch {0};
    float velocity {0.0f};
    int32 noteId {-1};
    float tuning {0.0f};
};

struct NoteExpressionValueEvent {
    NoteExpressionTypeID typeId {0};
    int32 noteId {-1};
    NoteExpressionValue value {0.0};
};

struct LegacyMIDICCOutEvent {
    uint8 controlNumber {0};
    int8 channel {0};
    int8 value {0};
    int8 value2 {0};
};

struct Event {
    int32 busIndex {0};
    int32 sampleOffset {0};
    TQuarterNotes ppqPosition {0.0};
    uint16 flags {0};
    enum EventTypes : uint16 {
        kNoteOnEvent = 0,
        kNoteOffEvent = 1,
        kDataEvent = 2,
        kPolyPressureEvent = 3,
        kNoteExpressionValueEvent = 4,
        kNoteExpressionTextEvent = 5,
        kChordEvent = 6,
        kScaleEvent = 7,
        kLegacyMIDICCOutEvent = 65535,
    };
    uint16 type {kNoteOnEvent};
    union {
        NoteOnEvent noteOn {};
        NoteOffEvent noteOff;
        NoteExpressionValueEvent noteExpressionValue;
        LegacyMIDICCOutEvent midiCCOut;
    };
};

class IParamValueQueue : public FUnknown {
public:
    virtual ParamID PLUGIN_API getParameterId() = 0;
    virtual int32 PLUGIN_API getPointCount() = 0;
    virtual tresult PLUGIN_API getPoint(int32 index, int32& sampleOffset, ParamValue& value) = 0;
    virtual tresult PLUGIN_API addPoint(int32 sampleOffset, ParamValue value, int32& index) = 0;

    static inline constexpr FUID iid {0x01263A18, 0xED074F6F, 0x98C9D356, 0x4686F9BA};
};

class IParameterChanges : public FUnknown {
public:
    virtual int32 PLUGIN_API getParameterCount() = 0;
    virtual IParamValueQueue* PLUGIN_API getParameterData(int32 index) = 0;
    virtual IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id, int32& index) = 0;

    static inline constexpr FUID iid {0xA4779663, 0x0BB64A56, 0xB44384A8, 0x466FEB9D};
};

class IEventList : public FUnknown {
public:
    virtual int32 PLUGIN_API getEventCount() = 0;
    virtual tresult PLUGIN_API getEvent(int32 index, Event& e) = 0;
    virtual tresult PLUGIN_API addEvent(Event& e) = 0;

    static inline constexpr FUID iid {0x3A2C4214, 0x346349FE, 0xB2C4F397, 0xB9695A44};
};

struct ProcessData {
    int32 processMode {kRealtime};
    int32 symbolicSampleSize {kSample32};
    int32 numSamples {0};
    int32 numInputs {0};
    int32 numOutputs {0};
    AudioBusBuffers* inputs {nullptr};
    AudioBusBuffers* outputs {nullptr};
    IParameterChanges* inputParameterChanges {nullptr};
    IParameterChanges* outputParameterChanges {nullptr};
    IEventList* inputEvents {nullptr};
    IEventList* outputEvents {nullptr};
    ProcessContext* processContext {nullptr};
};

struct ParameterInfo {
    ParamID id {0};
    String128 title {};
    String128 shortTitle {};
    String128 units {};
    int32 stepCount {0};
    ParamValue defaultNormalizedValue {0.0};
    int32 unitId {0};
    int32 flags {0};
    enum ParameterFlags {
        kNoFlags = 0,
        kCanAutomate = 1 << 0,
        kIsReadOnly = 1 << 1,
        kIsWrapAround = 1 << 2,
        kIsList = 1 << 3,
        kIsHidden = 1 << 4,
        kIsProgramChange = 1 << 15,   // the parameter selects a program (preset); NOT the bypass flag
        kIsBypass = 1 << 16,
    };
};

class IComponentHandler : public FUnknown {
public:
    virtual tresult PLUGIN_API beginEdit(ParamID id) = 0;
    virtual tresult PLUGIN_API performEdit(ParamID id, ParamValue valueNormalized) = 0;
    virtual tresult PLUGIN_API endEdit(ParamID id) = 0;
    virtual tresult PLUGIN_API restartComponent(int32 flags) = 0;
};

using Steinberg::IPlugView;   // defined in plugin_shell/vst3_view_abi.hpp; only pointers are used here

class IComponent : public IPluginBase {
public:
    virtual tresult PLUGIN_API getControllerClassId(TUID classId) = 0;
    virtual tresult PLUGIN_API setIoMode(IoMode mode) = 0;
    virtual int32 PLUGIN_API getBusCount(MediaType type, BusDirection dir) = 0;
    virtual tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) = 0;
    virtual tresult PLUGIN_API getRoutingInfo(RoutingInfo& inInfo, RoutingInfo& outInfo) = 0;
    virtual tresult PLUGIN_API activateBus(MediaType type, BusDirection dir, int32 index, TBool state) = 0;
    virtual tresult PLUGIN_API setActive(TBool state) = 0;
    virtual tresult PLUGIN_API setState(IBStream* state) = 0;
    virtual tresult PLUGIN_API getState(IBStream* state) = 0;

    static inline constexpr FUID iid {0xE831FF31, 0xF2D54301, 0x928EBBEE, 0x25697802};
};

class IAudioProcessor : public FUnknown {
public:
    virtual tresult PLUGIN_API setBusArrangements(
        SpeakerArrangement* inputs, int32 numInputs,
        SpeakerArrangement* outputs, int32 numOutputs) = 0;
    virtual tresult PLUGIN_API getBusArrangement(BusDirection dir, int32 index, SpeakerArrangement& arr) = 0;
    virtual tresult PLUGIN_API canProcessSampleSize(int32 symbolicSampleSize) = 0;
    virtual uint32 PLUGIN_API getLatencySamples() = 0;
    virtual tresult PLUGIN_API setupProcessing(ProcessSetup& setup) = 0;
    virtual tresult PLUGIN_API setProcessing(TBool state) = 0;
    virtual tresult PLUGIN_API process(ProcessData& data) = 0;
    virtual uint32 PLUGIN_API getTailSamples() = 0;

    static inline constexpr FUID iid {0x42043F99, 0xB7DA453C, 0xA569E79D, 0x9AAEC33D};
};

class IEditController : public IPluginBase {
public:
    virtual tresult PLUGIN_API setComponentState(IBStream* state) = 0;
    virtual tresult PLUGIN_API setState(IBStream* state) = 0;
    virtual tresult PLUGIN_API getState(IBStream* state) = 0;
    virtual int32 PLUGIN_API getParameterCount() = 0;
    virtual tresult PLUGIN_API getParameterInfo(int32 paramIndex, ParameterInfo& info) = 0;
    virtual tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue valueNormalized, String128 string) = 0;
    virtual tresult PLUGIN_API getParamValueByString(ParamID id, tchar* string, ParamValue& valueNormalized) = 0;
    virtual ParamValue PLUGIN_API normalizedParamToPlain(ParamID id, ParamValue valueNormalized) = 0;
    virtual ParamValue PLUGIN_API plainParamToNormalized(ParamID id, ParamValue plainValue) = 0;
    virtual ParamValue PLUGIN_API getParamNormalized(ParamID id) = 0;
    virtual tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue value) = 0;
    virtual tresult PLUGIN_API setComponentHandler(IComponentHandler* handler) = 0;
    virtual IPlugView* PLUGIN_API createView(FIDString name) = 0;

    static inline constexpr FUID iid {0xDCD7BBE3, 0x7742448D, 0xA874AACC, 0x979C759E};
};

class IHostApplication : public FUnknown {
public:
    virtual tresult PLUGIN_API getName(String128 name) = 0;
    virtual tresult PLUGIN_API createInstance(TUID cid, TUID _iid, void** obj) = 0;

    static inline constexpr FUID iid {0x58E595CC, 0xDB2D4969, 0x8B6AAF8C, 0x36A664E5};
};

// ============================================================================
// Parameter helpers + SingleComponentEffect base class
// ============================================================================

class RangeParameter {
public:
    RangeParameter(const char16* title, ParamID tag, const char16* units = nullptr,
                   ParamValue minPlain = 0.0, ParamValue maxPlain = 1.0,
                   ParamValue defaultValuePlain = 0.0, int32 stepCount = 0,
                   int32 flags = ParameterInfo::kCanAutomate)
        : minPlain_(minPlain), maxPlain_(maxPlain) {
        info_.id = tag;
        copyString128(info_.title, title);
        copyString128(info_.shortTitle, title);
        copyString128(info_.units, units);
        info_.stepCount = stepCount;
        info_.flags = flags;
        info_.defaultNormalizedValue = toNormalized(defaultValuePlain);
        valueNormalized_ = info_.defaultNormalizedValue;
    }

    const ParameterInfo& getInfo() const noexcept { return info_; }
    ParamValue getNormalized() const noexcept { return valueNormalized_; }
    bool setNormalized(ParamValue v) noexcept {
        valueNormalized_ = std::clamp(v, 0.0, 1.0);
        return true;
    }
    ParamValue toPlain(ParamValue norm) const noexcept {
        return minPlain_ + std::clamp(norm, 0.0, 1.0) * (maxPlain_ - minPlain_);
    }
    ParamValue toNormalized(ParamValue plain) const noexcept {
        if (maxPlain_ <= minPlain_) return 0.0;
        return std::clamp((plain - minPlain_) / (maxPlain_ - minPlain_), 0.0, 1.0);
    }

private:
    ParameterInfo info_ {};
    ParamValue minPlain_ {0.0};
    ParamValue maxPlain_ {1.0};
    ParamValue valueNormalized_ {0.0};
};

class ParameterContainer {
public:
    void addParameter(RangeParameter* param) {
        if (param) params_.emplace_back(param);
    }
    void removeAll() { params_.clear(); }
    int32 getParameterCount() const noexcept { return static_cast<int32>(params_.size()); }
    RangeParameter* getParameterByIndex(int32 index) const noexcept {
        if (index < 0 || static_cast<std::size_t>(index) >= params_.size()) return nullptr;
        return params_[static_cast<std::size_t>(index)].get();
    }
    RangeParameter* getParameter(ParamID tag) const noexcept {
        for (const auto& p : params_) {
            if (p->getInfo().id == tag) return p.get();
        }
        return nullptr;
    }

private:
    std::vector<std::unique_ptr<RangeParameter>> params_;
};

struct ProcessContextRequirements {
    uint32 flags {0};
    ProcessContextRequirements& needTransportState() noexcept { flags |= ProcessContext::kPlaying; return *this; }
    ProcessContextRequirements& needTempo() noexcept { flags |= ProcessContext::kTempoValid; return *this; }
    ProcessContextRequirements& needProjectTimeMusic() noexcept { flags |= ProcessContext::kProjectTimeMusicValid; return *this; }
};

class SingleComponentEffect : public IComponent, public IAudioProcessor, public IEditController {
public:
    SingleComponentEffect() = default;
    virtual ~SingleComponentEffect() = default;

    // FUnknown
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(_iid, FUnknown::iid.data) ||
            iidEqual(_iid, IPluginBase::iid.data) ||
            iidEqual(_iid, IComponent::iid.data)) {
            addRef();
            *obj = static_cast<IComponent*>(this);
            return kResultOk;
        }
        if (iidEqual(_iid, IAudioProcessor::iid.data)) {
            addRef();
            *obj = static_cast<IAudioProcessor*>(this);
            return kResultOk;
        }
        if (iidEqual(_iid, IEditController::iid.data)) {
            addRef();
            *obj = static_cast<IEditController*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount_; }
    uint32 PLUGIN_API release() override {
        const uint32 r = --refCount_;
        if (r == 0) delete this;
        return r;
    }

    // IPluginBase (shared by IComponent and IEditController)
    tresult PLUGIN_API initialize(FUnknown* context) override {
        hostContext_ = context;
        return kResultOk;
    }
    tresult PLUGIN_API terminate() override {
        audioInputs_.clear();
        audioOutputs_.clear();
        eventInputs_.clear();
        eventOutputs_.clear();
        parameters.removeAll();
        hostContext_ = nullptr;
        return kResultOk;
    }

    // IComponent
    tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection dir) override {
        const auto& list = busList(type, dir);
        return static_cast<int32>(list.size());
    }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& info) override {
        const auto& list = busList(type, dir);
        if (index < 0 || static_cast<std::size_t>(index) >= list.size()) return kInvalidArgument;
        info = list[static_cast<std::size_t>(index)].info;
        return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType type, BusDirection dir, int32 index, TBool state) override {
        auto& list = busList(type, dir);
        if (index < 0 || static_cast<std::size_t>(index) >= list.size()) return kInvalidArgument;
        list[static_cast<std::size_t>(index)].active = (state != 0);
        return kResultOk;
    }
    tresult PLUGIN_API setActive(TBool) override { return kResultOk; }
    tresult PLUGIN_API setState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API getState(IBStream*) override { return kResultOk; }

    // IAudioProcessor
    tresult PLUGIN_API setBusArrangements(
        SpeakerArrangement* inputs, int32 numInputs,
        SpeakerArrangement* outputs, int32 numOutputs) override {
        if (numInputs > static_cast<int32>(audioInputs_.size()) ||
            numOutputs > static_cast<int32>(audioOutputs_.size()))
            return kResultFalse;
        for (int32 i = 0; i < numInputs; ++i) {
            audioInputs_[static_cast<std::size_t>(i)].arrangement = inputs[i];
            audioInputs_[static_cast<std::size_t>(i)].info.channelCount = countChannels(inputs[i]);
        }
        for (int32 i = 0; i < numOutputs; ++i) {
            audioOutputs_[static_cast<std::size_t>(i)].arrangement = outputs[i];
            audioOutputs_[static_cast<std::size_t>(i)].info.channelCount = countChannels(outputs[i]);
        }
        return kResultOk;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection dir, int32 index, SpeakerArrangement& arr) override {
        const auto& list = (dir == kInput) ? audioInputs_ : audioOutputs_;
        if (index < 0 || static_cast<std::size_t>(index) >= list.size()) return kInvalidArgument;
        arr = list[static_cast<std::size_t>(index)].arrangement;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 symbolicSampleSize) override {
        return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
    }
    uint32 PLUGIN_API getLatencySamples() override { return 0; }
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override {
        processSetup = setup;
        return kResultOk;
    }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData&) override { return kResultOk; }
    uint32 PLUGIN_API getTailSamples() override { return 0; }

    // IEditController
    tresult PLUGIN_API setComponentState(IBStream*) override { return kResultOk; }
    int32 PLUGIN_API getParameterCount() override { return parameters.getParameterCount(); }
    tresult PLUGIN_API getParameterInfo(int32 paramIndex, ParameterInfo& info) override {
        auto* p = parameters.getParameterByIndex(paramIndex);
        if (!p) return kInvalidArgument;
        info = p->getInfo();
        return kResultOk;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue valueNormalized, String128 string) override {
        auto* p = parameters.getParameter(id);
        if (!p) return kInvalidArgument;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.4f", p->toPlain(valueNormalized));
        copyAsciiToString128(string, buf);
        return kResultOk;
    }
    tresult PLUGIN_API getParamValueByString(ParamID id, tchar*, ParamValue& valueNormalized) override {
        auto* p = parameters.getParameter(id);
        if (!p) return kInvalidArgument;
        valueNormalized = p->getNormalized();
        return kResultOk;
    }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID id, ParamValue valueNormalized) override {
        auto* p = parameters.getParameter(id);
        return p ? p->toPlain(valueNormalized) : valueNormalized;
    }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID id, ParamValue plainValue) override {
        auto* p = parameters.getParameter(id);
        return p ? p->toNormalized(plainValue) : plainValue;
    }
    ParamValue PLUGIN_API getParamNormalized(ParamID id) override {
        auto* p = parameters.getParameter(id);
        return p ? p->getNormalized() : 0.0;
    }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue value) override {
        auto* p = parameters.getParameter(id);
        if (!p) return kInvalidArgument;
        p->setNormalized(value);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* handler) override {
        componentHandler_ = handler;
        return kResultOk;
    }
    IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }

protected:
    struct BusEntry {
        BusInfo info {};
        SpeakerArrangement arrangement {SpeakerArr::kStereo};
        bool active {true};
    };

    static int32 countChannels(SpeakerArrangement arr) noexcept {
        int32 n = 0;
        while (arr) { n += static_cast<int32>(arr & 1u); arr >>= 1u; }
        return n;
    }

    void addAudioInput(const char16* name, SpeakerArrangement arr, BusType busType = kMain,
                       uint32 flags = BusInfo::kDefaultActive) {
        BusEntry b;
        b.info.mediaType = kAudio;
        b.info.direction = kInput;
        b.info.channelCount = countChannels(arr);
        copyString128(b.info.name, name);
        b.info.busType = busType;
        b.info.flags = flags;
        b.arrangement = arr;
        b.active = (flags & BusInfo::kDefaultActive) != 0;
        audioInputs_.push_back(b);
    }
    void addAudioOutput(const char16* name, SpeakerArrangement arr, BusType busType = kMain) {
        BusEntry b;
        b.info.mediaType = kAudio;
        b.info.direction = kOutput;
        b.info.channelCount = countChannels(arr);
        copyString128(b.info.name, name);
        b.info.busType = busType;
        b.info.flags = BusInfo::kDefaultActive;
        b.arrangement = arr;
        audioOutputs_.push_back(b);
    }
    void addEventInput(const char16* name, int32 channels = 16, BusType busType = kMain) {
        BusEntry b;
        b.info.mediaType = kEvent;
        b.info.direction = kInput;
        b.info.channelCount = channels;
        copyString128(b.info.name, name);
        b.info.busType = busType;
        b.info.flags = BusInfo::kDefaultActive;
        eventInputs_.push_back(b);
    }
    void addEventOutput(const char16* name, int32 channels = 16, BusType busType = kMain) {
        BusEntry b;
        b.info.mediaType = kEvent;
        b.info.direction = kOutput;
        b.info.channelCount = channels;
        copyString128(b.info.name, name);
        b.info.busType = busType;
        b.info.flags = BusInfo::kDefaultActive;
        eventOutputs_.push_back(b);
    }

    std::vector<BusEntry>& busList(MediaType type, BusDirection dir) {
        if (type == kAudio) return (dir == kInput) ? audioInputs_ : audioOutputs_;
        return (dir == kInput) ? eventInputs_ : eventOutputs_;
    }

    ProcessSetup processSetup {};
    ParameterContainer parameters;
    ProcessContextRequirements processContextRequirements;
    FUnknown* hostContext_ {nullptr};
    IComponentHandler* componentHandler_ {nullptr};

private:
    std::atomic<uint32> refCount_ {1};
    std::vector<BusEntry> audioInputs_;
    std::vector<BusEntry> audioOutputs_;
    std::vector<BusEntry> eventInputs_;
    std::vector<BusEntry> eventOutputs_;
};

// ============================================================================
// Minimal hosting helpers (used by stress_tests and vst3_abi_validator_test)
// ============================================================================

class HostApplication final : public IHostApplication {
public:
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(_iid, FUnknown::iid.data) || iidEqual(_iid, IHostApplication::iid.data)) {
            addRef();
            *obj = static_cast<IHostApplication*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount_; }
    uint32 PLUGIN_API release() override { return --refCount_; }
    tresult PLUGIN_API getName(String128 name) override {
        copyString128(name, STR16("Ember VST3 Test Host"));
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID, TUID, void** obj) override {
        if (obj) *obj = nullptr;
        return kNotImplemented;
    }

private:
    std::atomic<uint32> refCount_ {1};
};

class ParamValueQueue final : public IParamValueQueue {
public:
    explicit ParamValueQueue(ParamID id = 0) : id_(id) {}
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(_iid, FUnknown::iid.data) || iidEqual(_iid, IParamValueQueue::iid.data)) {
            addRef();
            *obj = static_cast<IParamValueQueue*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount_; }
    uint32 PLUGIN_API release() override { return --refCount_; }

    ParamID PLUGIN_API getParameterId() override { return id_; }
    int32 PLUGIN_API getPointCount() override { return static_cast<int32>(points_.size()); }
    tresult PLUGIN_API getPoint(int32 index, int32& sampleOffset, ParamValue& value) override {
        if (index < 0 || static_cast<std::size_t>(index) >= points_.size()) return kInvalidArgument;
        sampleOffset = points_[static_cast<std::size_t>(index)].offset;
        value = points_[static_cast<std::size_t>(index)].value;
        return kResultTrue;
    }
    tresult PLUGIN_API addPoint(int32 sampleOffset, ParamValue value, int32& index) override {
        index = static_cast<int32>(points_.size());
        points_.push_back({sampleOffset, value});
        return kResultTrue;
    }
    void setParameterId(ParamID id) noexcept { id_ = id; }
    void clear() { points_.clear(); }

private:
    struct Point { int32 offset; ParamValue value; };
    std::atomic<uint32> refCount_ {1};
    ParamID id_ {0};
    std::vector<Point> points_;
};

class ParameterChanges final : public IParameterChanges {
public:
    explicit ParameterChanges(int32 maxParams = 32) { queues_.reserve(static_cast<std::size_t>(std::max(1, maxParams))); }
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(_iid, FUnknown::iid.data) || iidEqual(_iid, IParameterChanges::iid.data)) {
            addRef();
            *obj = static_cast<IParameterChanges*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount_; }
    uint32 PLUGIN_API release() override { return --refCount_; }

    int32 PLUGIN_API getParameterCount() override { return static_cast<int32>(queues_.size()); }
    IParamValueQueue* PLUGIN_API getParameterData(int32 index) override {
        if (index < 0 || static_cast<std::size_t>(index) >= queues_.size()) return nullptr;
        return queues_[static_cast<std::size_t>(index)].get();
    }
    IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id, int32& index) override {
        for (std::size_t i = 0; i < queues_.size(); ++i) {
            if (queues_[i]->getParameterId() == id) {
                index = static_cast<int32>(i);
                return queues_[i].get();
            }
        }
        index = static_cast<int32>(queues_.size());
        queues_.push_back(std::make_unique<ParamValueQueue>(id));
        return queues_.back().get();
    }
    void clearQueue() { queues_.clear(); }

private:
    std::atomic<uint32> refCount_ {1};
    std::vector<std::unique_ptr<ParamValueQueue>> queues_;
};

class EventList final : public IEventList {
public:
    explicit EventList(int32 maxSize = 64) { events_.reserve(static_cast<std::size_t>(std::max(1, maxSize))); }
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(_iid, FUnknown::iid.data) || iidEqual(_iid, IEventList::iid.data)) {
            addRef();
            *obj = static_cast<IEventList*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount_; }
    uint32 PLUGIN_API release() override { return --refCount_; }

    int32 PLUGIN_API getEventCount() override { return static_cast<int32>(events_.size()); }
    tresult PLUGIN_API getEvent(int32 index, Event& e) override {
        if (index < 0 || static_cast<std::size_t>(index) >= events_.size()) return kInvalidArgument;
        e = events_[static_cast<std::size_t>(index)];
        return kResultTrue;
    }
    tresult PLUGIN_API addEvent(Event& e) override {
        events_.push_back(e);
        return kResultTrue;
    }
    void clear() { events_.clear(); }

private:
    std::atomic<uint32> refCount_ {1};
    std::vector<Event> events_;
};

} // namespace Vst

// ============================================================================
// Plugin Factory implementation (exported via GetPluginFactory)
// ============================================================================

using CreateClassFunc = FUnknown* (*)(void*);

class CPluginFactory final : public IPluginFactory2 {
public:
    CPluginFactory(const PFactoryInfo& info) : info_(info) {}

    void registerClass(const PClassInfo2& info, CreateClassFunc createFn) {
        classes_.push_back({info, createFn});
    }

    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(_iid, FUnknown::iid.data) ||
            iidEqual(_iid, IPluginFactory::iid.data)) {
            addRef();
            *obj = static_cast<IPluginFactory*>(this);
            return kResultOk;
        }
        if (iidEqual(_iid, IPluginFactory2::iid.data)) {
            addRef();
            *obj = static_cast<IPluginFactory2*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount_; }
    uint32 PLUGIN_API release() override {
        const uint32 r = --refCount_;
        if (r == 0) delete this;
        return r;
    }

    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override {
        if (!info) return kInvalidArgument;
        *info = info_;
        return kResultOk;
    }
    int32 PLUGIN_API countClasses() override {
        return static_cast<int32>(classes_.size());
    }
    tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override {
        if (!info || index < 0 || static_cast<std::size_t>(index) >= classes_.size())
            return kInvalidArgument;
        const auto& src = classes_[static_cast<std::size_t>(index)].info;
        std::memcpy(info->cid, src.cid, 16);
        info->cardinality = src.cardinality;
        std::memcpy(info->category, src.category, sizeof(info->category));
        std::memcpy(info->name, src.name, sizeof(info->name));
        return kResultOk;
    }
    tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override {
        if (!info || index < 0 || static_cast<std::size_t>(index) >= classes_.size())
            return kInvalidArgument;
        *info = classes_[static_cast<std::size_t>(index)].info;
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString cid, FIDString _iid, void** obj) override {
        if (!cid || !_iid || !obj) return kInvalidArgument;
        *obj = nullptr;
        for (const auto& entry : classes_) {
            if (std::memcmp(entry.info.cid, cid, 16) == 0 && entry.createFn) {
                FUnknown* inst = entry.createFn(nullptr);
                if (!inst) return kOutOfMemory;
                const tresult res = inst->queryInterface(_iid, obj);
                inst->release();
                return res;
            }
        }
        return kNoInterface;
    }

private:
    struct ClassEntry {
        PClassInfo2 info;
        CreateClassFunc createFn;
    };
    std::atomic<uint32> refCount_ {1};
    PFactoryInfo info_ {};
    std::vector<ClassEntry> classes_;
};

} // namespace Steinberg

#endif // EMBER_USE_EXTERNAL_VST3_SDK
