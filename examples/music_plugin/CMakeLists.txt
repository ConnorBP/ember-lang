# Hearthbox: the music generator as a VST3 instrument (docs/planning/plan_MUSIC_PLUGIN.md). Built after the filter plugin, whose
# generator tool, filter code and shell it uses.
option(EMBER_BUILD_MUSIC_PLUGIN "Build the music plugin (Hearthbox)" ON)
if(NOT EMBER_BUILD_MUSIC_PLUGIN OR NOT TARGET fp_aot)
    return()
endif()

set(HB_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(HB_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${HB_GEN_DIR})
set(HB_ROOT ${CMAKE_SOURCE_DIR})
set(HB_INCLUDES ${HB_DIR} ${CMAKE_SOURCE_DIR}/console/core ${CMAKE_SOURCE_DIR}/console/native ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/examples/filter_plugin ${CMAKE_SOURCE_DIR}/examples/filter_plugin/aot
    ${CMAKE_SOURCE_DIR}/examples/plugin_shell ${CMAKE_SOURCE_DIR}/examples/vst3_wrapper
    ${CMAKE_SOURCE_DIR}/extensions/audio ${CMAKE_SOURCE_DIR}/extensions/math)

# ---- the generator, compiled from Ember by the same tool as the filters ----
set(HB_GEN_CPP ${HB_GEN_DIR}/music_gen.gen.cpp)
add_custom_command(OUTPUT ${HB_GEN_CPP}
    COMMAND ember_aot ${CMAKE_SOURCE_DIR}/examples/music/music_gen.ember music_gen ${HB_GEN_CPP}
    DEPENDS ember_aot ${CMAKE_SOURCE_DIR}/examples/music/music_gen.ember
    COMMENT "ember_aot music_gen.ember" VERBATIM)

# ---- the parts every build of the plugin and its tests share ----
add_library(hb_core STATIC seq.cpp make.cpp hb_params.cpp hb_engine.cpp hb_state.cpp hb_project.cpp midi_file.cpp hb_edit.cpp hb_presets.cpp ${CMAKE_SOURCE_DIR}/examples/plugin_shell/ps_fs.cpp ${CMAKE_SOURCE_DIR}/examples/filter_plugin/filter_params.cpp ${HB_GEN_CPP})
set_target_properties(hb_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(hb_core PUBLIC ${HB_INCLUDES})
target_compile_features(hb_core PUBLIC cxx_std_17)
target_link_libraries(hb_core PUBLIC fp_aot ember)   # ember: src/safety.cpp (disable_memory_failsafe)
if(WIN32)
    target_link_libraries(hb_core PUBLIC shell32)   # SHGetFolderPathW: the real Documents folder
endif()

# ---- tests of the music side (no host) ----
add_executable(hb_seq tests/hb_seq.cpp)
target_link_libraries(hb_seq PRIVATE hb_core)
add_test(NAME hb_seq COMMAND hb_seq ${HB_ROOT})
set_tests_properties(hb_seq PROPERTIES TIMEOUT 300)

add_executable(hb_gen tests/hb_gen.cpp)
target_link_libraries(hb_gen PRIVATE hb_core)
add_test(NAME hb_gen COMMAND hb_gen ${HB_ROOT})
set_tests_properties(hb_gen PROPERTIES TIMEOUT 600)

add_executable(hb_engine tests/hb_engine_test.cpp)
target_link_libraries(hb_engine PRIVATE hb_core)
add_test(NAME hb_engine COMMAND hb_engine ${HB_ROOT})
set_tests_properties(hb_engine PROPERTIES TIMEOUT 900)

# ---- the shell, as the filter plugin has it (its variables are local to its directory) ----
find_package(Threads REQUIRED)
set(HB_SHELL_DIR ${CMAKE_SOURCE_DIR}/examples/plugin_shell)
set(HB_SHELL_SOURCES ${HB_SHELL_DIR}/shell_canvas.cpp ${HB_SHELL_DIR}/shell_font57.cpp ${HB_SHELL_DIR}/shell_view.cpp)
if(WIN32)
    list(APPEND HB_SHELL_SOURCES ${HB_SHELL_DIR}/shell_view_win32.cpp)
elseif(APPLE)
    list(APPEND HB_SHELL_SOURCES ${HB_SHELL_DIR}/shell_view_cocoa.mm)
else()
    list(APPEND HB_SHELL_SOURCES ${HB_SHELL_DIR}/shell_view_x11.cpp)
endif()

# ---- the window's pages, driven without a window (and the pictures of them with --pics) ----
add_executable(hb_ui_test tests/hb_ui_test.cpp hb_screen.cpp hb_screen_parts.cpp hb_screen_pages.cpp ${HB_SHELL_DIR}/shell_canvas.cpp ${HB_SHELL_DIR}/shell_font57.cpp)
target_include_directories(hb_ui_test PRIVATE ${HB_INCLUDES} ${HB_DIR}/tests)
target_compile_features(hb_ui_test PRIVATE cxx_std_17)
target_link_libraries(hb_ui_test PRIVATE hb_core Threads::Threads)
add_test(NAME hb_ui COMMAND hb_ui_test --root ${HB_ROOT})
set_tests_properties(hb_ui PROPERTIES TIMEOUT 300)

# ---- the plugin: Hearthbox.vst3 ----
add_library(hearthbox MODULE hb_plugin.cpp hb_screen.cpp hb_screen_parts.cpp hb_screen_pages.cpp ${HB_SHELL_SOURCES})
target_include_directories(hearthbox PRIVATE ${HB_INCLUDES})
target_compile_features(hearthbox PRIVATE cxx_std_17)
target_link_libraries(hearthbox PRIVATE hb_core Threads::Threads)
set_target_properties(hearthbox PROPERTIES PREFIX "" OUTPUT_NAME "Hearthbox" CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
set(HB_VST3_ROOT ${CMAKE_BINARY_DIR}/VST3)
if(WIN32)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        set(_hb_vst3_arch "arm64")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i[3-6]86|x86|X86)$")
        set(_hb_vst3_arch "x86")
    else()
        set(_hb_vst3_arch "x86_64")
    endif()
    set_target_properties(hearthbox PROPERTIES SUFFIX ".vst3"
        LIBRARY_OUTPUT_DIRECTORY ${HB_VST3_ROOT}/Hearthbox.vst3/Contents/${_hb_vst3_arch}-win RUNTIME_OUTPUT_DIRECTORY ${HB_VST3_ROOT}/Hearthbox.vst3/Contents/${_hb_vst3_arch}-win)
    target_link_options(hearthbox PRIVATE -static -static-libgcc -static-libstdc++)
    target_link_libraries(hearthbox PRIVATE user32 gdi32)
    set(HB_PLUGIN_FILE ${HB_VST3_ROOT}/Hearthbox.vst3)
elseif(APPLE)
    enable_language(OBJCXX)
    set_target_properties(hearthbox PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION vst3
        MACOSX_BUNDLE_INFO_PLIST ${HB_DIR}/Info.plist.in
        LIBRARY_OUTPUT_DIRECTORY ${HB_VST3_ROOT})
    target_link_libraries(hearthbox PRIVATE "-framework Cocoa" "-framework CoreGraphics")
    target_link_options(hearthbox PRIVATE -Wl,-exported_symbol,_GetPluginFactory -Wl,-exported_symbol,_bundleEntry -Wl,-exported_symbol,_bundleExit)
    set(HB_PLUGIN_FILE ${HB_VST3_ROOT}/Hearthbox.vst3)
else()
    find_package(X11 REQUIRED)
    target_include_directories(hearthbox PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(hearthbox PRIVATE ${X11_LIBRARIES})
    target_link_options(hearthbox PRIVATE -Wl,--exclude-libs,ALL)
    if(EMBER_LINUX_ARM64)
        set(_hb_vst3_arch "aarch64")
    elseif(EMBER_LINUX_X64)
        set(_hb_vst3_arch "x86_64")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        set(_hb_vst3_arch "aarch64")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i[3-6]86|x86|X86)$")
        set(_hb_vst3_arch "i386")
    elseif(CMAKE_SYSTEM_PROCESSOR)
        set(_hb_vst3_arch "${CMAKE_SYSTEM_PROCESSOR}")
    else()
        set(_hb_vst3_arch "x86_64")
    endif()
    set_target_properties(hearthbox PROPERTIES SUFFIX ".so"
        LIBRARY_OUTPUT_DIRECTORY ${HB_VST3_ROOT}/Hearthbox.vst3/Contents/${_hb_vst3_arch}-linux)
    set(HB_PLUGIN_FILE ${HB_VST3_ROOT}/Hearthbox.vst3/Contents/${_hb_vst3_arch}-linux/Hearthbox.so)
endif()

# ---- the test host: plays the part of a music program ----
set(HB_HOST_DIR ${HB_SHELL_DIR}/host)
if(WIN32)
    set(HB_HOST_PLATFORM ${HB_HOST_DIR}/host_win32.cpp)
elseif(APPLE)
    set(HB_HOST_PLATFORM ${HB_HOST_DIR}/host_cocoa.mm)
else()
    set(HB_HOST_PLATFORM ${HB_HOST_DIR}/host_x11.cpp)
endif()
add_executable(music_host host/music_host.cpp ${HB_HOST_PLATFORM})
target_include_directories(music_host PRIVATE ${HB_INCLUDES} ${HB_DIR}/host ${HB_HOST_DIR} ${HB_DIR}/tests)
target_compile_features(music_host PRIVATE cxx_std_17)
target_link_libraries(music_host PRIVATE hb_core Threads::Threads ${CMAKE_DL_LIBS})
add_dependencies(music_host hearthbox)
if(WIN32)
    target_link_libraries(music_host PRIVATE user32 gdi32 psapi -static -static-libgcc -static-libstdc++)
elseif(APPLE)
    target_link_libraries(music_host PRIVATE "-framework Cocoa" "-framework CoreGraphics" "-framework QuartzCore")
else()
    target_include_directories(music_host PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(music_host PRIVATE ${X11_LIBRARIES})
endif()
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/hb_out)
add_test(NAME hb_host COMMAND music_host ${HB_PLUGIN_FILE} --root ${HB_ROOT} --out ${CMAKE_BINARY_DIR}/hb_out)
set_tests_properties(hb_host PROPERTIES TIMEOUT 1500)

# ---- a tool that renders generated tunes to WAV and .mid (not a test) ----
add_executable(hb_render tools/hb_render.cpp)
target_link_libraries(hb_render PRIVATE hb_core)

# the files the render tool writes are read back by a reader written in Python that shares no code with the writer
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME hb_midi_py
        COMMAND ${CMAKE_COMMAND} -DRENDER=$<TARGET_FILE:hb_render> -DREADER=${HB_DIR}/tests/midi_read.py -DPY=${Python3_EXECUTABLE} -DOUT=${CMAKE_BINARY_DIR}/hb_out -P ${HB_DIR}/tests/midi_py.cmake)
    set_tests_properties(hb_midi_py PROPERTIES TIMEOUT 300)
endif()
