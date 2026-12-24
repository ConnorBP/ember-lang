# expect_fail.cmake -DEXE=... -DARGS="a b" -DENVVAR=NAME -DENVVAL=value
# A control that must fail: runs EXE with NAME=value in the environment and passes only when it did NOT exit with 0
# (a non-zero exit or a death by signal both count; ctest's WILL_FAIL does not take a signal as a failure).
separate_arguments(_args UNIX_COMMAND "${ARGS}")
set(ENV{${ENVVAR}} "${ENVVAL}")
execute_process(COMMAND ${EXE} ${_args} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc STREQUAL "0")
    message(FATAL_ERROR "control did not fail: ${ENVVAR}=${ENVVAL} ${EXE} exited 0")
endif()
message(STATUS "control failed as it must (${rc})")
