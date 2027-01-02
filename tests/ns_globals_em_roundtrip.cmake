# ctest helper (ns_globals and GA-LANG-01 defer-on-throw round trips): `ember emit-em SRC OUT` then `ember run --allow-unsigned-em --load-em OUT --fn main`;
# the loaded module's exit code must equal EXPECT. Pins that namespace-qualified
# globals (same bare name, different types) keep distinct slots through the
# serialized v5 IR + globals image.
execute_process(COMMAND ${EMBER_CLI} emit-em ${SRC} ${OUT} RESULT_VARIABLE emit_rc
                OUTPUT_VARIABLE emit_out ERROR_VARIABLE emit_err)
if(NOT emit_rc EQUAL 0)
    message(FATAL_ERROR "emit-em failed (${emit_rc}): ${emit_out}${emit_err}")
endif()
execute_process(COMMAND ${EMBER_CLI} run --allow-unsigned-em --load-em ${OUT} --fn main RESULT_VARIABLE run_rc
                OUTPUT_VARIABLE run_out ERROR_VARIABLE run_err)
if(NOT run_rc EQUAL ${EXPECT})
    message(FATAL_ERROR "expected exit ${EXPECT}, got ${run_rc}: ${run_out}${run_err}")
endif()
