if(WIN32)
    # Resolve the Qt DLLs from the SDK linked by this build.
    set(ENV{PATH} "${qt_runtime_dir};$ENV{PATH}")
endif()

if(NOT DEFINED test_timeout)
    set(test_timeout 90)
endif()

execute_process(
    COMMAND "${test_executable}" -platform offscreen
    TIMEOUT "${test_timeout}"
    RESULT_VARIABLE test_result
)
if(NOT test_result STREQUAL "0")
    message(FATAL_ERROR "Offscreen Qt test failed (${test_result}): ${test_executable}")
endif()
