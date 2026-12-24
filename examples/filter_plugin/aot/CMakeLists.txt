# The ahead-of-time compiled filters (docs/planning/plan_FILTER_PLUGIN.md 3.4): ember_aot turns the Ember filter scripts of
# examples/filters into machine code at build time; fp_aot is the library with the four filters. Used by the filter plugin and by
# the console's music (console/native/pocket_filters.cpp), so nothing is compiled when a console starts.
# The code is made for the architecture ember_aot runs on. A cross build runs it under qemu (below).
set(FP_FILTER_DIR ${CMAKE_SOURCE_DIR}/examples/filters)
set(FP_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${FP_GEN_DIR})
set(FP_FILTERS howl cascade prism squelch)
set(FP_MIX_EFFECTS reverb_room bus_glue)

# EMBER_GLIBC_COMPAT_SRC: the old-glibc shim of the cross build (empty elsewhere); the generator runs on the old system's glibc under qemu
add_executable(ember_aot ember_aot.cpp ${EMBER_GLIBC_COMPAT_SRC})
target_include_directories(ember_aot PRIVATE ${CMAKE_SOURCE_DIR}/examples/vst3_wrapper ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extensions/audio ${CMAKE_SOURCE_DIR}/extensions/math)
target_link_libraries(ember_aot PRIVATE ember_frontend ember ember_ext_audio ember_ext_math ember_ext_opt ember_frontend ember)
if(WIN32)
    # a build tool: no DLLs beyond the system's
    target_link_options(ember_aot PRIVATE -static)
endif()
if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    # the generator is an arm64 binary: run it under qemu (the sysroot of the toolchain file is its filesystem)
    find_program(EMBER_AOT_QEMU qemu-aarch64)
    if(NOT EMBER_AOT_QEMU)
        message(FATAL_ERROR "cross build: ember_aot (the filters' build step) must run under qemu-aarch64, which is not installed")
    endif()
    if(CMAKE_SYSROOT)
        set(_ember_aot_root ${CMAKE_SYSROOT})
    else()
        set(_ember_aot_root /usr/aarch64-linux-gnu)
    endif()
    set_target_properties(ember_aot PROPERTIES CROSSCOMPILING_EMULATOR "${EMBER_AOT_QEMU};-cpu;cortex-a35;-L;${_ember_aot_root}")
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
foreach(_f ${FP_MIX_EFFECTS})
    set(_out ${FP_GEN_DIR}/${_f}.gen.cpp)
    add_custom_command(OUTPUT ${_out}
        COMMAND ember_aot ${FP_FILTER_DIR}/${_f}.ember ${_f} ${_out}
        DEPENDS ember_aot ${FP_FILTER_DIR}/${_f}.ember
        COMMENT "ember_aot ${_f}.ember"
        VERBATIM)
    list(APPEND FP_GEN_SOURCES ${_out})
endforeach()

add_library(fp_aot STATIC aot_instance.cpp builtin.cpp ${FP_GEN_SOURCES})
set_target_properties(fp_aot PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(fp_aot PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extensions/audio ${CMAKE_SOURCE_DIR}/extensions/math)
target_link_libraries(fp_aot PUBLIC ember_ext_audio ember_ext_math ember)
