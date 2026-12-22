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
