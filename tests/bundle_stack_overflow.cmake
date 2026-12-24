# bundle_stack_overflow.cmake -DBUNDLER=... -DSTUB=... -DSRC=... -DOUT_DIR=...
# Bundles a script that recurses far past the stack and runs it: the exit code must be 70 and the message must say
# "stack overflow" (GA-SAFE-06), not a crash (SIGSEGV) as before.
execute_process(COMMAND ${BUNDLER} ${SRC} ${OUT_DIR}/deep_bundle --stub ${STUB} RESULT_VARIABLE brc OUTPUT_QUIET ERROR_VARIABLE berr)
if(NOT brc EQUAL 0)
    message(FATAL_ERROR "bundling failed (${brc}): ${berr}")
endif()
# With the usual 8 MiB stack: some machines (GitHub's Linux runners) allow 16 MiB, where 15 MiB of frames simply fit.
execute_process(COMMAND sh -c "ulimit -s 8192 && exec \"$1\"" sh ${OUT_DIR}/deep_bundle RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 70)
    message(FATAL_ERROR "expected exit 70 (a stack overflow trap), got ${rc}: ${err}")
endif()
if(NOT err MATCHES "stack overflow")
    message(FATAL_ERROR "the message does not say stack overflow: ${err}")
endif()
message(STATUS "bundle_stack_overflow: PASS (${rc}: ${err})")
