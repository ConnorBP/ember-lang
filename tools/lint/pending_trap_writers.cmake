# ctest pending_trap_writers: no source writes context_t::pending_trap directly. The writers
# (raise_pending_trap, clear_pending_trap, set_pending_trap_carried) live in src/context.hpp and keep
# pending_trap_flag (the byte JIT code reads after every native call) and pending_budget_left in step.
# Run: cmake -DREPO=<repo root> -P tools/lint/pending_trap_writers.cmake
if(NOT REPO)
    message(FATAL_ERROR "pending_trap_writers: pass -DREPO=<repo root>")
endif()
file(GLOB_RECURSE _srcs
    "${REPO}/src/*.cpp" "${REPO}/src/*.hpp" "${REPO}/src/*.h"
    "${REPO}/extensions/*.cpp" "${REPO}/extensions/*.hpp" "${REPO}/extensions/*.h"
    "${REPO}/console/*.cpp" "${REPO}/console/*.hpp" "${REPO}/console/*.h")
set(_bad "")
set(_checked 0)
foreach(_f IN LISTS _srcs)
    if(_f STREQUAL "${REPO}/src/context.hpp")
        continue()
    endif()
    math(EXPR _checked "${_checked} + 1")
    file(READ "${_f}" _txt)
    # pending_trap followed by an assignment (not ==, not a member like pending_trap_flag).
    if(_txt MATCHES "pending_trap[ \t\r\n]*=[^=]")
        list(APPEND _bad "${_f}")
    endif()
endforeach()
if(_checked LESS 50)
    message(FATAL_ERROR "pending_trap_writers: only ${_checked} files scanned (wrong REPO?)")
endif()
if(_bad)
    string(REPLACE ";" "\n  " _list "${_bad}")
    message(FATAL_ERROR "direct writes to pending_trap outside src/context.hpp (use raise_pending_trap / "
            "clear_pending_trap / set_pending_trap_carried):\n  ${_list}")
endif()
message(STATUS "pending_trap_writers: ${_checked} files scanned, no direct writes")
