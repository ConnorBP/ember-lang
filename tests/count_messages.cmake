# Counts the diagnostics a checker prints for one file: -DEXE=sema_check -DSRC=file -DWANT=N
# (a diagnostic line is "<file>:<line>:<col>: <text>").
execute_process(COMMAND ${EXE} ${SRC} OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
string(REGEX MATCHALL "[^\n]*\\.ember:[0-9]+:[0-9]+: [^\n]*" lines "${out}${err}")
list(LENGTH lines n)
if(NOT n EQUAL WANT)
    message(FATAL_ERROR "expected ${WANT} diagnostic(s), got ${n}:\n${out}${err}")
endif()
