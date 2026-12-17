# ctest helper (GA-TOOL-12): `ember test DIR` must fail for an unannotated file
# (no `// expect:`, no classified filename prefix) that does not compile, and
# must pass for one that does. Unannotated files used to be parse-only, so an
# undefined name reported "ok 1/1".
file(REMOVE_RECURSE ${WORK})
file(MAKE_DIRECTORY ${WORK}/bad ${WORK}/good)
file(WRITE ${WORK}/bad/my_test.ember "fn main() -> i64 {\n    return undefined_name + 1;\n}\n")
file(WRITE ${WORK}/good/my_test.ember "fn main() -> i64 {\n    return 1;\n}\n")
execute_process(COMMAND ${EMBER_CLI} test ${WORK}/bad RESULT_VARIABLE bad_rc
                OUTPUT_VARIABLE bad_out ERROR_VARIABLE bad_err)
if(bad_rc EQUAL 0)
    message(FATAL_ERROR "false green: unannotated file with an undefined name passed: ${bad_out}${bad_err}")
endif()
execute_process(COMMAND ${EMBER_CLI} test ${WORK}/good RESULT_VARIABLE good_rc
                OUTPUT_VARIABLE good_out ERROR_VARIABLE good_err)
if(NOT good_rc EQUAL 0)
    message(FATAL_ERROR "valid unannotated file failed (${good_rc}): ${good_out}${good_err}")
endif()
