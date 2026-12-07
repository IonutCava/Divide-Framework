if(NOT GIT_EXECUTABLE OR NOT DEFINED SOURCE_DIR OR NOT DEFINED PATCH_FILE)
    message(FATAL_ERROR "GIT_EXECUTABLE, SOURCE_DIR and PATCH_FILE are required")
endif()

file(READ "${SOURCE_DIR}/cegui/src/GlobalEventSet.cpp" content)
if(content MATCHES "Reuse one buffer per thread")
    return()
endif()

execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply --whitespace=nowarn "${PATCH_FILE}"
    WORKING_DIRECTORY "${SOURCE_DIR}"
    RESULT_VARIABLE result
)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Failed to apply ${PATCH_FILE} (${result})")
endif()
