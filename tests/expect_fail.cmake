# expect_fail.cmake -DEXE=... -DARGS="a b" -DENVVAR=NAME -DENVVAL=value
# A control that must fail: runs EXE with NAME=value in the environment and passes only when it did NOT exit with 0
# (a non-zero exit or a death by signal both count; ctest's WILL_FAIL does not take a signal as a failure).
separate_arguments(_args UNIX_COMMAND "${ARGS}")
set(ENV{${ENVVAR}} "${ENVVAL}")
execute_process(COMMAND ${EXE} ${_args} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
# A program that could not be started has not failed as a control: 126, 127, qemu's 255, or cmake's own text for it.
if(rc MATCHES "^(126|127|255)$" OR rc MATCHES "No such file" OR rc MATCHES "[Ee]xec format" OR rc MATCHES "[Pp]ermission denied")
    message(FATAL_ERROR "the control could not be started (${rc}): ${EXE}: ${err}")
endif()
if(rc STREQUAL "0")
    message(FATAL_ERROR "control did not fail: ${ENVVAR}=${ENVVAL} ${EXE} exited 0")
endif()
message(STATUS "control failed as it must (${rc})")
