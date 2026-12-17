# ctest helper (GA-TOOL-12): `ember test DIR` must fail for an unannotated file
# (no `// expect:`, no classified filename prefix) that does not compile, and
# must pass for one that does. Unannotated files used to be parse-only, so an
# undefined name reported "ok 1/1".
# No cleanup step: every subdirectory holds exactly one file and each run rewrites
# it with file(WRITE), so a rerun sees the same inputs without deleting anything.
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

# `// expect-error:` marks a negative test whatever the file is called: an
# unprefixed file that fails sema with the pinned message passes; one that
# compiles clean fails (it used to be sema-checked as positive, then fail with
# "expected 0 got 2" and ignore the annotation).
file(MAKE_DIRECTORY ${WORK}/neg_ok ${WORK}/neg_bad)
file(WRITE ${WORK}/neg_ok/my_neg.ember "// expect-error: undefined_name\nfn main() -> i64 {\n    return undefined_name + 1;\n}\n")
file(WRITE ${WORK}/neg_bad/my_neg.ember "// expect-error: undefined_name\nfn main() -> i64 {\n    return 1;\n}\n")
execute_process(COMMAND ${EMBER_CLI} test ${WORK}/neg_ok RESULT_VARIABLE rc
                OUTPUT_VARIABLE o1 ERROR_VARIABLE e1)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "unprefixed expect-error negative test failed (${rc}): ${o1}${e1}")
endif()
execute_process(COMMAND ${EMBER_CLI} test ${WORK}/neg_bad RESULT_VARIABLE rc
                OUTPUT_VARIABLE o2 ERROR_VARIABLE e2)
if(rc EQUAL 0)
    message(FATAL_ERROR "expect-error file that compiles clean passed: ${o2}${e2}")
endif()
