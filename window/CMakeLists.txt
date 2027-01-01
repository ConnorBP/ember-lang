# Ember Window (docs/planning/plan_EMBER_WINDOW.md): a project of its own that takes the language from the repository's root
# CMakeLists.txt. The root file is not changed and does not know this one: it is an input of the console's web modules
# (tools/console_inputs_hash.sh), and one changed byte there would ask for new modules.
#
#   native: cmake -G Ninja -S window -B build_window && cmake --build build_window && ctest --test-dir build_window -R '^window_' --output-on-failure
#           (the names matter: the root project brings its own tests along, which are not built here)
#   web:    window/tools/build_web.sh   (Emscripten; ember_window.wasm and the files beside it)
#
# New files are found by their place: core/*.cpp is the core, tests/native/*.cpp is one test program.
cmake_minimum_required(VERSION 3.16)
project(ember_window LANGUAGES C CXX)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(EMSCRIPTEN)
    set(EMBER_WASM_INTERP ON CACHE BOOL "" FORCE)
    set(EMBER_WASM_EH wasm CACHE STRING "" FORCE)
else()
    set(EMBER_NO_JIT ON CACHE BOOL "" FORCE)      # this host runs on the interpreter everywhere
endif()
set(EMBER_BUILD_VST3 OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_BINARY_DIR}/ember EXCLUDE_FROM_ALL)
# core/sema_guard.hpp stands in front of the language's sources in this build only: it bounds what unknown names cost (plan section 2.1).
if(MSVC)
    target_compile_options(ember_frontend PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/core/sema_guard.hpp")
else()
    target_compile_options(ember_frontend PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/core/sema_guard.hpp\">")
endif()

set(EW_CORE_SOURCES "" CACHE STRING "Other sources than core/*.cpp (experiments only)")
if(NOT EW_CORE_SOURCES)
    file(GLOB EW_CORE CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/core/*.cpp)
else()
    set(EW_CORE ${EW_CORE_SOURCES})
endif()

# -ffp-contract=off: no fused a*b+c anywhere, as in the interpreter. console/core is there for its headers only (the font and the
# music sequencer are compiled a second time, against a run's own state); nothing of the console is linked.
set(EW_COMPILE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -ffp-contract=off)
set(EW_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/core ${CMAKE_CURRENT_SOURCE_DIR}/../console/core ${CMAKE_CURRENT_SOURCE_DIR}/..)

if(EMSCRIPTEN)
    set(EW_EXCEPTIONS -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=1)
    set(EW_LINK -O3 ${EW_EXCEPTIONS} --no-entry -sSTANDALONE_WASM=1 -sFILESYSTEM=0 -sASSERTIONS=0 -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=16MB -sMAXIMUM_MEMORY=96MB -sSTACK_SIZE=4MB -Wl,--stack-first)
    if(EW_CORE)
        # A module without Emscripten's JavaScript: ember_window.mjs is written by hand and hands in the few imports itself
        # (window/tests/wasm/imports_test.mjs pins them). --stack-first: a stack that runs over is a clean trap, never a changed variable.
        add_executable(ember_window ${EW_CORE})
        set_target_properties(ember_window PROPERTIES SUFFIX ".wasm")
        target_include_directories(ember_window PRIVATE ${EW_INCLUDE})
        target_compile_definitions(ember_window PRIVATE EMBER_WASM_INTERP)
        target_compile_options(ember_window PRIVATE ${EW_COMPILE} ${EW_EXCEPTIONS})
        target_link_libraries(ember_window PRIVATE ember_frontend ember ember_ext_math)
        target_link_options(ember_window PRIVATE ${EW_LINK})
    endif()
    if(EW_CORE)
        # The engine with the emitter, for whoever compiles a game ahead of time (docs/planning/plan_EMBER_WINDOW_COMPILED.md): the same sources, the same flags.
        file(GLOB EW_COMPILER CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/compile/*.cpp)
        add_executable(ember_window_compile ${EW_CORE} ${EW_COMPILER})
        set_target_properties(ember_window_compile PROPERTIES SUFFIX ".wasm")
        target_include_directories(ember_window_compile PRIVATE ${EW_INCLUDE})
        target_compile_definitions(ember_window_compile PRIVATE EMBER_WASM_INTERP)
        target_compile_options(ember_window_compile PRIVATE ${EW_COMPILE} ${EW_EXCEPTIONS})
        target_link_libraries(ember_window_compile PRIVATE ember_frontend ember ember_ext_math)
        target_link_options(ember_window_compile PRIVATE ${EW_LINK})
    endif()
    if(EW_CORE)
        # The engine and the compiler with the faults of the tests in them (EW_TEST_FAULTS, core/window_internal.hpp) and one function more to switch them, for
        # window/tests/compiled: a game.wasm runs nowhere but in WebAssembly, so its guards can only be taken away there. Never part of dist.
        # (The emitter is compiled once more here, with its own switches for faults: EMBER_WASM_MUTANTS. The one in the library has none.)
        add_executable(ew_faults ${EW_CORE} ${EW_COMPILER} tests/compiled/faults_abi.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/thin_emit_wasm.cpp)
        set_target_properties(ew_faults PROPERTIES SUFFIX ".wasm")
        target_include_directories(ew_faults PRIVATE ${EW_INCLUDE})
        target_compile_definitions(ew_faults PRIVATE EMBER_WASM_INTERP EW_TEST_FAULTS=1 EMBER_WASM_MUTANTS=1)
        target_compile_options(ew_faults PRIVATE ${EW_COMPILE} ${EW_EXCEPTIONS})
        target_link_libraries(ew_faults PRIVATE ember_frontend ember ember_ext_math)
        target_link_options(ew_faults PRIVATE ${EW_LINK})
    endif()
    # A core without a language, for tests/wasm only: it stops the JavaScript engine, or has no memory, where a test asks for it. Never part of dist.
    add_executable(ew_standin tests/wasm/standin.cpp)
    set_target_properties(ew_standin PROPERTIES SUFFIX ".wasm")
    target_include_directories(ew_standin PRIVATE core)
    target_compile_options(ew_standin PRIVATE ${EW_COMPILE})
    target_link_options(ew_standin PRIVATE -O2 --no-entry -sSTANDALONE_WASM=1 -sFILESYSTEM=0 -sASSERTIONS=0 -sALLOW_MEMORY_GROWTH=1)
else()
    enable_testing()
    find_package(Threads REQUIRED)
    add_executable(ew_contract_check tests/contract/contract_check.cpp)
    target_include_directories(ew_contract_check PRIVATE core)
    add_test(NAME window_contract COMMAND ew_contract_check)
    if(EW_CORE)
        file(GLOB EW_COMPILER CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/compile/*.cpp)
        add_library(ember_window_core STATIC ${EW_CORE} ${EW_COMPILER})
        target_include_directories(ember_window_core PUBLIC ${EW_INCLUDE})
        target_compile_options(ember_window_core PRIVATE ${EW_COMPILE})
        # Natively the core is there for its tests only: with this it holds the faults they put in to see that they are found. The module that
        # is given away is never built with it, and has no switch of that kind.
        target_compile_definitions(ember_window_core PUBLIC EW_TEST_FAULTS=1)
        target_link_libraries(ember_window_core PUBLIC ember_frontend ember ember_ext_math Threads::Threads)
        file(GLOB EW_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/native/*.cpp)
        if(EW_TESTS)
            add_executable(ew_core_test ${EW_TESTS})
            target_link_libraries(ew_core_test PRIVATE ember_window_core)
            add_test(NAME window_core COMMAND ew_core_test ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(window_core PROPERTIES TIMEOUT 600)
        endif()
    endif()
endif()
