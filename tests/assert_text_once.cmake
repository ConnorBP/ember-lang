# An assert's text is printed once: "ember: RUNTIME TRAP: assertion failed: <text>" and no trailing "(assertion failed)".
# -DEXE=ember_cli -DSRC=fixture.ember
execute_process(COMMAND ${EXE} run ${SRC} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
set(all "${out}${err}")
if(NOT all MATCHES "RUNTIME TRAP: assertion failed: n must be positive")
    message(FATAL_ERROR "the trap line is missing the assert's text:\n${all}")
endif()
if(all MATCHES "\\(assertion failed\\)")
    message(FATAL_ERROR "the reason is repeated after the assert's text:\n${all}")
endif()
