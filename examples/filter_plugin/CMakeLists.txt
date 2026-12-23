# The filters as one VST3 plugin (docs/planning/plan_FILTER_PLUGIN.md). Everything here is built from the
# filter scripts in examples/filters/ at build time, so a fix to a script arrives by merging alone.
#
# EMBER_BUILD_FILTER_PLUGIN: the ahead-of-time generator, the plugin, and its tests.
option(EMBER_BUILD_FILTER_PLUGIN "Build the filter plugin (ahead-of-time compiled Ember filters)" ON)
if(NOT EMBER_BUILD_FILTER_PLUGIN)
    return()
endif()

set(FP_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(FP_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${FP_GEN_DIR})
set(FP_FILTER_DIR ${CMAKE_SOURCE_DIR}/examples/filters)
set(FP_FILTERS howl cascade prism squelch)

# ---- the generator ----
add_executable(ember_aot aot/ember_aot.cpp)
target_include_directories(ember_aot PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extensions/audio ${CMAKE_SOURCE_DIR}/extensions/math)
target_link_libraries(ember_aot PRIVATE ember_frontend ember ember_ext_audio ember_ext_math ember_frontend ember)
if(WIN32)
    # a build tool: no DLLs beyond the system's
    target_link_options(ember_aot PRIVATE -static)
endif()

set(FP_GEN_SOURCES)
foreach(_f ${FP_FILTERS})
    set(_out ${FP_GEN_DIR}/${_f}.gen.cpp)
    add_custom_command(OUTPUT ${_out}
        COMMAND ember_aot ${FP_FILTER_DIR}/${_f}_vst.ember ${_f} ${_out}
        DEPENDS ember_aot ${FP_FILTER_DIR}/${_f}_vst.ember
        COMMENT "ember_aot ${_f}_vst.ember"
        VERBATIM)
    list(APPEND FP_GEN_SOURCES ${_out})
endforeach()

add_library(fp_aot STATIC aot/aot_instance.cpp aot/builtin.cpp ${FP_GEN_SOURCES})
set_target_properties(fp_aot PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(fp_aot PUBLIC ${FP_DIR}/aot
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extensions/audio ${CMAKE_SOURCE_DIR}/extensions/math)
target_link_libraries(fp_aot PUBLIC ember_ext_audio ember_ext_math ember)

# ---- tests ----
if(TARGET ember_vst3_processor)
    add_executable(fp_aot_equal tests/aot_equal.cpp)
    target_link_libraries(fp_aot_equal PRIVATE fp_aot ember_vst3_processor)
    add_test(NAME fp_aot_equal COMMAND fp_aot_equal ${FP_FILTER_DIR} 60000)
    set_tests_properties(fp_aot_equal PROPERTIES TIMEOUT 300)
endif()

# ---- the shell: canvas, the editor window, and the platform windows ----
find_package(Threads REQUIRED)
set(SHELL_DIR ${CMAKE_SOURCE_DIR}/examples/plugin_shell)
set(FP_SHELL_SOURCES ${SHELL_DIR}/shell_canvas.cpp ${SHELL_DIR}/shell_font57.cpp ${SHELL_DIR}/shell_view.cpp)
if(WIN32)
    list(APPEND FP_SHELL_SOURCES ${SHELL_DIR}/shell_view_win32.cpp)
elseif(APPLE)
    list(APPEND FP_SHELL_SOURCES ${SHELL_DIR}/shell_view_cocoa.mm)
else()
    list(APPEND FP_SHELL_SOURCES ${SHELL_DIR}/shell_view_x11.cpp)
endif()
set(FP_INCLUDES ${SHELL_DIR} ${CMAKE_SOURCE_DIR}/examples/vst3_wrapper ${CMAKE_SOURCE_DIR}/console/core
    ${FP_DIR} ${FP_DIR}/aot ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extensions/audio ${CMAKE_SOURCE_DIR}/extensions/math)

# ---- the plugin: Cinderbox.vst3 ----
add_library(cinderbox MODULE
    filter_plugin.cpp ${SHELL_DIR}/ps_fs.cpp filter_params.cpp filter_presets.cpp filter_engine.cpp filter_state.cpp filter_screen.cpp filter_code_page.cpp filter_curve.cpp script_host.cpp ${FP_SHELL_SOURCES})
target_include_directories(cinderbox PRIVATE ${FP_INCLUDES})
target_compile_features(cinderbox PRIVATE cxx_std_17)
target_link_libraries(cinderbox PRIVATE fp_aot ember_vst3_processor ember_frontend Threads::Threads)
set_target_properties(cinderbox PROPERTIES PREFIX "" OUTPUT_NAME "Cinderbox" CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
set(FP_VST3_ROOT ${CMAKE_BINARY_DIR}/VST3)
if(WIN32)
    # the bundle layout the VST3 format asks for on Windows: Cinderbox.vst3\Contents\x86_64-win\Cinderbox.vst3
    set_target_properties(cinderbox PROPERTIES SUFFIX ".vst3"
        LIBRARY_OUTPUT_DIRECTORY ${FP_VST3_ROOT}/Cinderbox.vst3/Contents/x86_64-win RUNTIME_OUTPUT_DIRECTORY ${FP_VST3_ROOT}/Cinderbox.vst3/Contents/x86_64-win)
    # one binary, no DLLs beyond what Windows itself has
    target_link_options(cinderbox PRIVATE -static -static-libgcc -static-libstdc++)
    target_link_libraries(cinderbox PRIVATE user32 gdi32 shell32)
    set(FP_PLUGIN_FILE ${FP_VST3_ROOT}/Cinderbox.vst3)
elseif(APPLE)
    enable_language(OBJCXX)
    set_target_properties(cinderbox PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION vst3
        MACOSX_BUNDLE_INFO_PLIST ${FP_DIR}/Info.plist.in
        LIBRARY_OUTPUT_DIRECTORY ${FP_VST3_ROOT})
    target_link_libraries(cinderbox PRIVATE "-framework Cocoa" "-framework CoreGraphics")
    target_link_options(cinderbox PRIVATE -Wl,-exported_symbol,_GetPluginFactory -Wl,-exported_symbol,_bundleEntry -Wl,-exported_symbol,_bundleExit)
    set(FP_PLUGIN_FILE ${FP_VST3_ROOT}/Cinderbox.vst3)
else()
    find_package(X11 REQUIRED)
    target_include_directories(cinderbox PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(cinderbox PRIVATE ${X11_LIBRARIES})
    target_link_options(cinderbox PRIVATE -Wl,--exclude-libs,ALL)
    set_target_properties(cinderbox PROPERTIES SUFFIX ".so"
        LIBRARY_OUTPUT_DIRECTORY ${FP_VST3_ROOT}/Cinderbox.vst3/Contents/x86_64-linux)
    set(FP_PLUGIN_FILE ${FP_VST3_ROOT}/Cinderbox.vst3/Contents/x86_64-linux/Cinderbox.so)
endif()

# ---- unit test of the plugin's tables and state (no host) ----
add_executable(fp_unit tests/unit.cpp filter_params.cpp filter_state.cpp)
target_include_directories(fp_unit PRIVATE ${FP_INCLUDES})
target_link_libraries(fp_unit PRIVATE fp_aot)
add_test(NAME fp_unit COMMAND fp_unit)

# the factory presets through the engine: loudness, stability, distinctness, the player's preset files
add_executable(fp_preset_test tests/preset_test.cpp filter_engine.cpp filter_params.cpp filter_presets.cpp script_host.cpp filter_curve.cpp)
target_include_directories(fp_preset_test PRIVATE ${FP_INCLUDES})
target_compile_features(fp_preset_test PRIVATE cxx_std_17)
target_link_libraries(fp_preset_test PRIVATE fp_aot ember_vst3_processor ember_frontend Threads::Threads)
add_test(NAME fp_presets COMMAND fp_preset_test)
set_tests_properties(fp_presets PROPERTIES TIMEOUT 900)

# the screens without a window: mouse, keys, wheel, automation, presets, the idle cost
add_executable(fp_ui_test tests/ui_test.cpp filter_screen.cpp filter_code_page.cpp filter_params.cpp filter_presets.cpp ${SHELL_DIR}/shell_canvas.cpp ${SHELL_DIR}/shell_font57.cpp)
target_include_directories(fp_ui_test PRIVATE ${FP_INCLUDES})
target_compile_features(fp_ui_test PRIVATE cxx_std_17)
target_link_libraries(fp_ui_test PRIVATE fp_aot Threads::Threads)
add_test(NAME fp_ui COMMAND fp_ui_test)
set_tests_properties(fp_ui PROPERTIES TIMEOUT 300)

# the measured curve against the filter lab's circuit models
if(TARGET ember_vst3_processor AND EXISTS ${CMAKE_SOURCE_DIR}/tools/filter_lab/models_circuits.cpp)
    add_executable(fp_curve_test tests/curve_test.cpp filter_curve.cpp filter_params.cpp
        ${CMAKE_SOURCE_DIR}/tools/filter_lab/models_circuits.cpp ${CMAKE_SOURCE_DIR}/tools/filter_lab/dsp.cpp)
    target_include_directories(fp_curve_test PRIVATE ${FP_INCLUDES} ${CMAKE_SOURCE_DIR}/tools/filter_lab)
    target_compile_features(fp_curve_test PRIVATE cxx_std_17)
    target_link_libraries(fp_curve_test PRIVATE fp_aot ember_vst3_processor Threads::Threads)
    add_test(NAME fp_curve COMMAND fp_curve_test)
    set_tests_properties(fp_curve PROPERTIES TIMEOUT 300)
endif()

# ---- the test host (loads the built .vst3 as a music program does) ----
set(HOST_DIR ${SHELL_DIR}/host)
if(WIN32)
    set(HOST_PLATFORM ${HOST_DIR}/host_win32.cpp)
elseif(APPLE)
    set(HOST_PLATFORM ${HOST_DIR}/host_cocoa.mm)
else()
    set(HOST_PLATFORM ${HOST_DIR}/host_x11.cpp)
endif()
add_executable(plugin_host ${HOST_DIR}/plugin_host.cpp ${HOST_PLATFORM})
target_include_directories(plugin_host PRIVATE ${FP_INCLUDES})
target_compile_features(plugin_host PRIVATE cxx_std_17)
target_link_libraries(plugin_host PRIVATE ember_vst3_processor Threads::Threads)
add_dependencies(plugin_host cinderbox)
if(WIN32)
    target_link_libraries(plugin_host PRIVATE user32 gdi32 psapi -static -static-libgcc -static-libstdc++)
elseif(APPLE)
    enable_language(OBJCXX)
    target_link_libraries(plugin_host PRIVATE "-framework Cocoa" "-framework CoreGraphics" "-framework QuartzCore")
else()
    find_package(X11 REQUIRED)
    target_include_directories(plugin_host PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(plugin_host PRIVATE ${X11_LIBRARIES} ${CMAKE_DL_LIBS})
endif()
set(HOST_ARGS ${FP_PLUGIN_FILE} --out ${CMAKE_BINARY_DIR}/fp_pictures --scripts ${FP_FILTER_DIR}
    --golden ${FP_DIR}/params.golden --hash-file ${CMAKE_BINARY_DIR}/fp_pictures/hashes.txt)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/fp_pictures)
add_test(NAME fp_host COMMAND plugin_host ${HOST_ARGS})
set_tests_properties(fp_host PROPERTIES TIMEOUT 1800)
