# Ember VST3 Audio Plugin Wrapper
#
# Builds 100% self-contained using MIT-compatible VST3 COM ABI headers
# (vst3_abi.hpp) with NO external submodule requirement across Linux x64,
# Windows x64, and macOS ARM64.
# Optionally supports an external Steinberg VST3 SDK when -DEMBER_VST3_SDK_DIR=...
# is explicitly supplied.

set(EMBER_VST3_USE_EXTERNAL OFF)
if(EMBER_VST3_SDK_DIR AND EXISTS "${EMBER_VST3_SDK_DIR}/CMakeLists.txt")
    set(EMBER_VST3_USE_EXTERNAL ON)
    set(EMBER_VST3_SDK_ROOT "${EMBER_VST3_SDK_DIR}")
    set(public_sdk_SOURCE_DIR "${EMBER_VST3_SDK_ROOT}/public.sdk")
endif()

set(EMBER_VST3_PROCESSOR_SOURCES
    vst3_abi.hpp
    audio_pipeline.hpp
    audio_pipeline.cpp
    vst3_ember_processor.h
    vst3_ember_processor.cpp
)

if(EMBER_VST3_USE_EXTERNAL)
    list(APPEND EMBER_VST3_PROCESSOR_SOURCES
        ${public_sdk_SOURCE_DIR}/source/vst/vstsinglecomponenteffect.h
        ${public_sdk_SOURCE_DIR}/source/vst/vstsinglecomponenteffect.cpp
    )
endif()

add_library(ember_vst3_processor STATIC ${EMBER_VST3_PROCESSOR_SOURCES})
set_target_properties(ember_vst3_processor PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(ember_vst3_processor PUBLIC cxx_std_17)
target_compile_definitions(ember_vst3_processor PUBLIC
    EMBER_VST3_DEFAULT_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/gain_vst.ember"
    SMTG_PLATFORM_64=$<IF:$<EQUAL:${CMAKE_SIZEOF_VOID_P},8>,1,0>
    $<$<PLATFORM_ID:Windows>:UNICODE>
    $<$<PLATFORM_ID:Windows>:_UNICODE>)
target_include_directories(ember_vst3_processor PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/extensions/audio
    ${CMAKE_SOURCE_DIR}/extensions/math
    ${CMAKE_SOURCE_DIR}/extensions/opt)
target_link_libraries(ember_vst3_processor PUBLIC
    ember
    ember_frontend
    ember_ext_audio
    ember_ext_math
    ember_ext_opt)

if(EMBER_VST3_USE_EXTERNAL)
    target_compile_definitions(ember_vst3_processor PUBLIC EMBER_USE_EXTERNAL_VST3_SDK=1)
    target_include_directories(ember_vst3_processor PUBLIC
        ${EMBER_VST3_SDK_ROOT}
        ${public_sdk_SOURCE_DIR})
    target_link_libraries(ember_vst3_processor PUBLIC sdk)
    smtg_add_vst3plugin(ember_gain vst3_ember_factory.cpp vst3_ember_entry.cpp)
    if(SMTG_WIN AND SMTG_CREATE_BUNDLE_FOR_WINDOWS AND NOT CMAKE_CONFIGURATION_TYPES)
        get_target_property(EMBER_VST3_WIN_ARCH ember_gain SMTG_WIN_ARCHITECTURE_NAME)
        set_target_properties(ember_gain PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY
                "${CMAKE_BINARY_DIR}/VST3/${CMAKE_BUILD_TYPE}/ember_gain.vst3/Contents/${EMBER_VST3_WIN_ARCH}")
    endif()
    if(MINGW)
        target_compile_definitions(sdk PRIVATE
            "aligned_alloc(numBytes,alignment)=_aligned_malloc(numBytes,alignment)"
            "aligned_free(addr,alignment)=_aligned_free(addr)")
    endif()
    if(MINGW AND TARGET validator)
        target_link_options(validator PRIVATE -municode)
    endif()
    smtg_target_add_plugin_resources(ember_gain RESOURCES gain_vst.ember synth_vst.ember)
else()
    # Real loadable .vst3 shared library module organized in standard VST3 bundle layout.
    add_library(ember_gain MODULE
        vst3_ember_factory.cpp
        vst3_ember_entry.cpp
    )
    target_compile_features(ember_gain PRIVATE cxx_std_17)
    target_include_directories(ember_gain PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/extensions/audio
        ${CMAKE_SOURCE_DIR}/extensions/math)

    if(WIN32)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
            set(_ember_vst3_arch "arm64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i[3-6]86|x86|X86)$")
            set(_ember_vst3_arch "x86")
        else()
            set(_ember_vst3_arch "x86_64")
        endif()
        set(_ember_vst3_dir "${CMAKE_BINARY_DIR}/VST3/ember_gain.vst3/Contents/${_ember_vst3_arch}-win")
        set(_ember_vst3_suffix ".vst3")
    elseif(APPLE)
        set(_ember_vst3_bundle_contents "${CMAKE_BINARY_DIR}/VST3/ember_gain.vst3/Contents")
        set(_ember_vst3_dir "${_ember_vst3_bundle_contents}/MacOS")
        set(_ember_vst3_suffix "")
        set(_ember_vst3_plist "${CMAKE_CURRENT_BINARY_DIR}/ember_gain_Info.plist")
        file(WRITE "${_ember_vst3_plist}"
"<?xml version=\"1.0\" encoding=\"UTF-8\"?>
<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">
<plist version=\"1.0\">
<dict>
    <key>CFBundleDevelopmentRegion</key><string>English</string>
    <key>CFBundleExecutable</key><string>ember_gain</string>
    <key>CFBundleIdentifier</key><string>org.ember.ember-gain</string>
    <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
    <key>CFBundleName</key><string>Ember DSP</string>
    <key>CFBundlePackageType</key><string>BNDL</string>
    <key>CFBundleShortVersionString</key><string>1.0.0</string>
    <key>CFBundleSignature</key><string>????</string>
    <key>CFBundleVersion</key><string>1.0.0</string>
    <key>LSMinimumSystemVersion</key><string>11.0</string>
    <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
")
        add_custom_command(TARGET ember_gain POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_ember_vst3_bundle_contents}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_ember_vst3_plist}"
                "${_ember_vst3_bundle_contents}/Info.plist")
    else()
        if(EMBER_LINUX_ARM64)
            set(_ember_vst3_arch "aarch64")
        elseif(EMBER_LINUX_X64)
            set(_ember_vst3_arch "x86_64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
            set(_ember_vst3_arch "aarch64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i[3-6]86|x86|X86)$")
            set(_ember_vst3_arch "i386")
        elseif(CMAKE_SYSTEM_PROCESSOR)
            set(_ember_vst3_arch "${CMAKE_SYSTEM_PROCESSOR}")
        else()
            set(_ember_vst3_arch "x86_64")
        endif()
        set(_ember_vst3_dir "${CMAKE_BINARY_DIR}/VST3/ember_gain.vst3/Contents/${_ember_vst3_arch}-linux")
        set(_ember_vst3_suffix ".so")
    endif()

    set_target_properties(ember_gain PROPERTIES
        PREFIX ""
        OUTPUT_NAME "ember_gain"
        SUFFIX "${_ember_vst3_suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${_ember_vst3_dir}"
        RUNTIME_OUTPUT_DIRECTORY "${_ember_vst3_dir}")
endif()

target_link_libraries(ember_gain PRIVATE ember_vst3_processor)

add_subdirectory(stress_tests)
