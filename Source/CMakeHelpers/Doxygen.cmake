# Copyright (c) 2026 DIVIDE-Studio

set(DIVIDE_DOXYGEN_FILTER "\\\"${CMAKE_COMMAND}\\\" -P Tools/Doxygen/DoxygenFilter.cmake")
if(CMAKE_HOST_WIN32)
    # Doxygen appends a quoted input path. Keep cmd.exe from stripping the executable's quotes.
    string(PREPEND DIVIDE_DOXYGEN_FILTER "call ")
endif()

# Doxygen parses headers independently, without the engine's precompiled header.
# Import the actual property and managed type definitions, including their helpers.
block(PROPAGATE DIVIDE_DOXYGEN_MACROS)
    set(DIVIDE_DOXYGEN_MACROS "")
    foreach(header IN ITEMS PlatformDataTypes.h PlatformDefines.h)
        set(path "${CMAKE_CURRENT_LIST_DIR}/../Platform/Headers/${header}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
        file(READ "${path}" contents)
        string(REPLACE "\\\n" " " contents "${contents}")
        string(REPLACE ";" "\\;" contents "${contents}")
        string(REGEX MATCHALL "#define (EXP|GET_3RD_ARG|GET_4TH_ARG|(___DETAIL_)?(VIRTUAL_)?(PROPERTY|REFERENCE|POINTER)_[A-Z_0-9]+|FWD_DECLARE_MANAGED_(CLASS|STRUCT)|TYPEDEF_SMART_POINTERS_FOR_TYPE)\\([^\n]*" definitions "${contents}")
        foreach(definition IN LISTS definitions)
            string(REGEX REPLACE "^#define ([^(]+\\([^)]*\\)) *" "\\1=" definition "${definition}")
            string(REGEX REPLACE "[ \t]+" " " definition "${definition}")
            string(REPLACE "\"" "\\\"" definition "${definition}")
            string(APPEND DIVIDE_DOXYGEN_MACROS "PREDEFINED += \"${definition}\"\n")
        endforeach()
    endforeach()
endblock()
