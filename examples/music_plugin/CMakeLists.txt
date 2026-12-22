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
add_library(hb_core STATIC seq.cpp make.cpp hb_params.cpp hb_engine.cpp ${CMAKE_SOURCE_DIR}/examples/filter_plugin/filter_params.cpp ${HB_GEN_CPP})
set_target_properties(hb_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(hb_core PUBLIC ${HB_INCLUDES})
target_compile_features(hb_core PUBLIC cxx_std_17)
target_link_libraries(hb_core PUBLIC fp_aot)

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
