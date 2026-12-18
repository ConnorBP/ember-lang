if(NOT DEFINED PREVIEW_EXE OR NOT DEFINED INPUT_SOURCE)
    message(FATAL_ERROR "PREVIEW_EXE and INPUT_SOURCE are required")
endif()
# read_line expects the stdin payload to be the path, not the source contents.
# Generate it here so CMake's path uses forward slashes on Windows too.
# Optional: -DEXPECT=<rc> (default 42), -DCHECK_BANNER=OFF. The stdin file is
# named after the input so parallel tests never share it.
if(NOT DEFINED EXPECT)
    set(EXPECT 42)
endif()
if(NOT DEFINED CHECK_BANNER)
    set(CHECK_BANNER ON)
endif()
get_filename_component(input_name "${INPUT_SOURCE}" NAME_WE)
set(stdin_file "${CMAKE_CURRENT_BINARY_DIR}/selfhost_preview_stdin_${input_name}.txt")
file(WRITE "${stdin_file}" "${INPUT_SOURCE}\n")
set(_emu "")
if(DEFINED EMULATOR AND NOT EMULATOR STREQUAL "")
    separate_arguments(_emu UNIX_COMMAND "${EMULATOR}")
endif()
execute_process(
    COMMAND ${_emu} "${PREVIEW_EXE}"
    INPUT_FILE "${stdin_file}"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    TIMEOUT 60)
# The default fixture computes twice(21), proving the generated code actually ran.
if(NOT rc EQUAL ${EXPECT})
    message(FATAL_ERROR "self-host preview returned ${rc}, expected ${EXPECT}\nstdout:\n${out}\nstderr:\n${err}")
endif()
if(CHECK_BANNER AND NOT out MATCHES "ember self-host preview")
    message(FATAL_ERROR "preview banner missing\nstdout:\n${out}")
endif()
