# Copyright (c) 2026 DIVIDE-Studio
cmake_minimum_required(VERSION 3.29.2)

# Doxygen passes the input path as the last argument. Preserve line numbers
# so that links still point at the unfiltered source in the HTML browser.
set(input_path "${CMAKE_ARGV3}")
get_filename_component(name "${input_path}" NAME)
file(READ "${input_path}" source)
if(name STREQUAL "MathVectors.inl")
    # Resolve the alias only in the SIMD definitions, never in its declaration.
    string(REPLACE "float4::" "vec4<F32>::" source "${source}")
elseif(name STREQUAL "FileManagement.h")
    # Raw regex literals confuse Doxygen's comment parser.
    string(REGEX REPLACE " = ctll::fixed_string[^\n]*;" ";" source "${source}")
elseif(name STREQUAL "RenderAPIWrapper.h")
    # Anonymous derived structs share field names. Give each a documentation scope.
    foreach(field IN ITEMS mesh task)
        string(REGEX REPLACE "struct : public CommonParams([^{]*\\{[^}]*\\} _${field};)" "struct ${field}_details : public CommonParams\\1" source "${source}")
    endforeach()
elseif(name STREQUAL "Script.inl")
    # Doxygen treats delegation to a different specialization as recursive inheritance.
    string(REPLACE "struct CallableTraits : CallableTraits<decltype(&T::operator())>" "struct CallableTraits" source "${source}")
elseif(name STREQUAL "String.h" OR name STREQUAL "ResourcePath.h")
    # The third-party fmt headers are outside the documentation inputs.
    string(PREPEND source "namespace fmt {} ")
endif()

# CMake's message() writes to stderr. Stream the filtered text to stdout instead.
string(RANDOM token)
set(temp "Output/Doxygen/html/.${token}.tmp")
file(WRITE "${temp}" "${source}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E cat "${temp}" COMMAND_ERROR_IS_FATAL ANY)
file(REMOVE "${temp}")
