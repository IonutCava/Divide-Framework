# Copyright (c) 2026 DIVIDE-Studio
cmake_minimum_required (VERSION 3.29.2)

include(CMakeDependentOption)

option(BUILD_TESTING_INTERNAL "Build unit test executables" ON)
cmake_dependent_option(RUN_TESTING_INTERNAL "Run unit test after every build" ON BUILD_TESTING_INTERNAL OFF)

option(ENABLE_JUST_MY_CODE "Enable just my code debugging in MSVC in debug builds (/JMC)" OFF)
option(PRINT_ALL_CMAKE_VARIABLES "Print all of the CMake variables and their values at the end of the configure step. Mostly for debugging." OFF)
option(SHOW_CONSOLE_WINDOW "Show the console window and Win32 builds and direct all log output to it" OFF)
option(ENABLE_MIMALLOC "Use mimalloc to override malloc/free calls" OFF)
option(ENABLE_OPTICK_PROFILER "Enable Optick instrumentation" OFF)
option(ENABLE_DYNAMIC_DEOPTIMISATION "Enable Dynamic Deoptimisation" OFF)
option(DIVIDE_DEBUG_ITERATORS "Use MSVC iterator debugging (_ITERATOR_DEBUG_LEVEL=2) in Debug builds instead of standard library hardening" OFF)
set(DIVIDE_VECTOR_EXTENSION_SET "AVX2" CACHE STRING "Required SIMD extension set (AUTO, SSE42, AVX, AVX2, AVX512, NEON). Unsupported requested x86 levels fail configuration.")
set_property(CACHE DIVIDE_VECTOR_EXTENSION_SET PROPERTY STRINGS "AUTO" "SSE42" "AVX" "AVX2" "AVX512" "NEON")

include("${CMAKE_CURRENT_LIST_DIR}/Source/CMakeHelpers/PlatformHelpers/OptimizeForArchitecture.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Source/CMakeHelpers/PlatformHelpers/ToggleVectorExtensions.cmake")

set(vcpkg ${CMAKE_CURRENT_LIST_DIR}/vcpkg/scripts/buildsystems/vcpkg.cmake)

if(NOT CMAKE_TOOLCHAIN_FILE OR NOT EXISTS "${CMAKE_TOOLCHAIN_FILE}")
    if(CMAKE_TOOLCHAIN_FILE AND NOT EXISTS "${CMAKE_TOOLCHAIN_FILE}")

        message(FATAL_ERROR "CMAKE_TOOLCHAIN_FILE was set to '${CMAKE_TOOLCHAIN_FILE}' but does not exist. Fix the path or unset it to use the bundled vcpkg submodule.")

    endif()

    if(NOT EXISTS "${vcpkg}")
        # Auto-bootstrap: try to initialize the vcpkg git submodule, then fall
        # back to a shallow clone so that configure works without any manual
        # setup step (e.g. when a CI agent or Copilot agent clones the repo
        # without --recurse-submodules).
        find_package(Git QUIET)
        if(GIT_FOUND)
            if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/.git")
                message(STATUS "vcpkg submodule not initialized - running git submodule update --init ...")
                execute_process(
                    COMMAND "${GIT_EXECUTABLE}" submodule update --init -- vcpkg
                    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
                    RESULT_VARIABLE _vcpkg_submodule_result
                    ERROR_VARIABLE _vcpkg_submodule_err
                    ERROR_STRIP_TRAILING_WHITESPACE
                    OUTPUT_QUIET
                    TIMEOUT 60
                )
                if(NOT "${_vcpkg_submodule_result}" STREQUAL "0")
                    message(WARNING "git submodule update failed or timed out (result ${_vcpkg_submodule_result}): ${_vcpkg_submodule_err}; will try cloning vcpkg directly...")
                endif()
            endif()

            if(NOT EXISTS "${vcpkg}")
                if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/.git")

                    message(STATUS "Cloning vcpkg from GitHub (this may take a moment)...")

                    execute_process(

                        COMMAND "${GIT_EXECUTABLE}" clone

                            --depth 1

                            "https://github.com/microsoft/vcpkg.git"

                            "${CMAKE_CURRENT_LIST_DIR}/vcpkg"

                        RESULT_VARIABLE _vcpkg_clone_result

                        ERROR_VARIABLE _vcpkg_clone_err

                        ERROR_STRIP_TRAILING_WHITESPACE

                        OUTPUT_QUIET

                        TIMEOUT 180

                    )

                    if(NOT "${_vcpkg_clone_result}" STREQUAL "0")

                        message(WARNING "git clone of vcpkg failed or timed out (result ${_vcpkg_clone_result}): ${_vcpkg_clone_err}.")

                    endif()

                else()

                    message(WARNING "vcpkg submodule update failed; refusing to auto-clone an unpinned vcpkg in a git checkout. Please run: git submodule update --init -- vcpkg")

                endif()
            endif()
        else()
            message(STATUS "Git executable not found; cannot auto-initialize vcpkg.")
        endif()
    endif()

    if(EXISTS "${vcpkg}")
        set(CMAKE_TOOLCHAIN_FILE "${vcpkg}" CACHE FILEPATH "CMake toolchain file")
    else()
        message(FATAL_ERROR
            "Missing VCPKG CMake toolchain file.\n"
            "Please initialize the vcpkg submodule manually:\n"
            "  git submodule update --init vcpkg\n"
            "Or set CMAKE_TOOLCHAIN_FILE to an existing vcpkg toolchain path.")
    endif()
endif()
  
message(STATUS "vcpkg toolchain found in: ${CMAKE_TOOLCHAIN_FILE}")

cmake_policy(SET CMP0017 NEW)
cmake_policy(SET CMP0045 NEW)
cmake_policy(SET CMP0077 NEW)
cmake_policy(SET CMP0141 NEW)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(FETCHCONTENT_QUIET TRUE)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# Caller-supplied overlays come first so they can override the project's. vcpkg writes these lists back to the cache,
# so drop the duplicate a reconfigure appends.
list(APPEND VCPKG_OVERLAY_PORTS "${CMAKE_CURRENT_LIST_DIR}/Source/CMakeHelpers/OverlayPorts")
list(REMOVE_DUPLICATES VCPKG_OVERLAY_PORTS)
list(APPEND VCPKG_OVERLAY_TRIPLETS "${CMAKE_CURRENT_LIST_DIR}/Source/CMakeHelpers/OverlayTriplets")
list(REMOVE_DUPLICATES VCPKG_OVERLAY_TRIPLETS)
# Every library a Debug build links must agree on _ITERATOR_DEBUG_LEVEL, so the vcpkg ports switch triplet with the engine.
# Only the project's own x64 triplets are switched. With any other triplet the caller chose, iterator debugging stays at
# the compiler default so the engine still matches its ports.
set(DIVIDE_ITERATOR_DEBUG_OFF FALSE)
if (WINDOWS_OS_BUILD)
    if (VCPKG_TARGET_TRIPLET MATCHES "^x64-windows(-no-iterator-debug)?$" OR
        (NOT VCPKG_TARGET_TRIPLET AND "$ENV{PROCESSOR_ARCHITECTURE}" STREQUAL "AMD64"))
        if (DIVIDE_DEBUG_ITERATORS)
            set(VCPKG_TARGET_TRIPLET "x64-windows" CACHE STRING "" FORCE)
        else()
            set(VCPKG_TARGET_TRIPLET "x64-windows-no-iterator-debug" CACHE STRING "" FORCE)
            set(DIVIDE_ITERATOR_DEBUG_OFF TRUE)
        endif()
    elseif (NOT DIVIDE_DEBUG_ITERATORS)
        message(STATUS "Keeping MSVC iterator debugging: DIVIDE_DEBUG_ITERATORS=OFF needs the x64-windows-no-iterator-debug triplet, not '${VCPKG_TARGET_TRIPLET}'")
    endif()

    # find_package caches each package's location, so after a triplet switch drop every cached path into another
    # triplet's install; otherwise a port could link at the other triplet's _ITERATOR_DEBUG_LEVEL.
    if (VCPKG_TARGET_TRIPLET)
        get_cmake_property(DIVIDE_CACHED_VARIABLES CACHE_VARIABLES)
        foreach (DIVIDE_CACHED_VARIABLE IN LISTS DIVIDE_CACHED_VARIABLES)
            if ("$CACHE{${DIVIDE_CACHED_VARIABLE}}" MATCHES "vcpkg_installed/([^/;]+)" AND NOT CMAKE_MATCH_1 STREQUAL VCPKG_TARGET_TRIPLET)
                unset(${DIVIDE_CACHED_VARIABLE} CACHE)
            endif()
        endforeach()
    endif()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/Source/CMakeHelpers/ValidateSIMDRequest.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Source/CMakeHelpers/ConfigureDependencies.cmake")

project(
    Divide-Framework
    VERSION 0.5.0
    LANGUAGES C CXX
    HOMEPAGE_URL "https://divide-studio.co.uk"
    DESCRIPTION "A test framework for various game development and rendering techniques"
)

configure_file(Source/CMakeHelpers/EngineMetadata.h.in generated/EngineMetadata.h @ONLY)
include(Source/CMakeHelpers/Doxygen.cmake)
configure_file(ToolConfig/Doxyfile.in Doxyfile @ONLY)

option(DIVIDE_DOCS_ON_CONFIGURE "Generate HTML documentation on each configure when Doxygen is available" ON)
find_program(DIVIDE_DOXYGEN_EXECUTABLE NAMES doxygen)
if(DIVIDE_DOXYGEN_EXECUTABLE)
    set(docs_command "${CMAKE_COMMAND}"
        "-DDOXYGEN=${DIVIDE_DOXYGEN_EXECUTABLE}"
        "-DDOXYFILE=${CMAKE_CURRENT_BINARY_DIR}/Doxyfile"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/ToolConfig/GenerateDocs.cmake"
    )
    add_custom_target(docs COMMAND ${docs_command} WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
    if(DIVIDE_DOCS_ON_CONFIGURE)
        message(STATUS "Generating Doxygen HTML documentation")
        execute_process(COMMAND ${docs_command} WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE docs_result)
        if(NOT docs_result STREQUAL "0")
            message(WARNING "Documentation generation failed. Retry with the docs target.")
        endif()
    endif()
elseif(DIVIDE_DOCS_ON_CONFIGURE)
    message(STATUS "Doxygen not found, skipping HTML documentation")
endif()

set(PROJECT_LICENSE_FILE "${CMAKE_SOURCE_DIR}/../LICENSE" CACHE FILEPATH "Path to the license file for this project.")

set(APP_LIB_DIVIDE "Divide-Framework-Lib")
set(APP_EXE_DIVIDE "Divide-Framework")
set(APP_EXE_PROJECT_MANAGER "Divide-Project-Manager")

set(APP_BUILD_EXES ${APP_EXE_DIVIDE} ${APP_EXE_PROJECT_MANAGER} )
set(APP_TEST_EXES "")


if( BUILD_TESTING_INTERNAL )
    set(APP_EXE_TEST_PLATFORM "Divide-Test-Platform")
    set(APP_EXE_TEST_ENGINE "Divide-Test-Engine")

    list(APPEND APP_TEST_EXES ${APP_EXE_TEST_PLATFORM} ${APP_EXE_TEST_ENGINE} )
    list(APPEND APP_BUILD_EXES ${APP_TEST_EXES} )
endif() #BUILD_TESTING_INTERNAL

set(APP_BUILD_TARGETS ${APP_LIB_DIVIDE} ${APP_BUILD_EXES} )

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

set(MSVC_COMPILER OFF) 
set(CLANG_COMPILER OFF)
set(GNU_COMPILER OFF)
set(CLANG_MSVC_FRONTEND OFF)
set(EXTRA_COMPILE_FLAGS "")
set(EXTRA_LINK_FLAGS "")

if( DEFINED ENV{GITHUB_ACTIONS} )
    set(IS_GITHUB_ACTIONS TRUE)
else()
    set(IS_GITHUB_ACTIONS FALSE)
endif()

message("Trying to match compiler for ID: ${CMAKE_CXX_COMPILER_ID}")

if( "${CMAKE_CXX_COMPILER_ID}" STREQUAL "MSVC" )
    set(MSVC_COMPILER ON) 
    add_compile_definitions( USING_MSVC )
    message("Using MSVC compiler")
elseif( "${CMAKE_CXX_COMPILER_ID}" STREQUAL "Clang" OR "${CMAKE_CXX_COMPILER_ID}" STREQUAL "AppleClang" )
    set(CLANG_COMPILER ON) 
    add_compile_definitions( USING_CLANG )
    message("Using Clang compiler.")

    if( CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" )
        set(CLANG_MSVC_FRONTEND ON)
        add_compile_definitions( USING_MSVC_FRONTEND )
        message("Using MSVC frontend for the Clang compiler.")
    endif()
elseif( "${CMAKE_CXX_COMPILER_ID}" STREQUAL "GNU" )
    message("Using GNU compiler")
    set(GNU_COMPILER ON) 
    add_compile_definitions( USING_GCC )
else()
    message(FATAL_ERROR "Unsupported compiler: ${CMAKE_CXX_COMPILER_ID}. Please use MSVC, Clang or GCC.")
endif()

if( WINDOWS_OS_BUILD )
    message("Detected Windows Build")
    add_compile_definitions( IS_WINDOWS_BUILD )
elseif( LINUX_OS_BUILD )
    message("Detected Linux Build")
    add_compile_definitions( IS_LINUX_BUILD )
elseif( MAC_OS_BUILD )
    message("Detected MacOS Build")
    add_compile_definitions( IS_MACOS_BUILD )
else()
    message(FATAL_ERROR "Unknown target operating system!")
endif()

if( ENABLE_OPTICK_PROFILER )
    add_compile_definitions( USE_OPTICK=1 )
    add_compile_definitions( OPTICK_ENABLE_GPU_VULKAN=1 )
    message("Enabling Optick sampling!")
else()
    add_compile_definitions( USE_OPTICK=0 )
    message("Optick sampling disabled!")
endif()

if( ENABLE_FUNCTION_PROFILING )
    add_compile_definitions( ENABLE_FUNCTION_PROFILING )
    message("Enabling internal function sampling!")
else()
    message("Disabling internal function sampling!")
endif()

if( ENABLE_MIMALLOC )
    add_compile_definitions( ENABLE_MIMALLOC )
    message("Using mimalloc allocator.")
endif()

if( DIVIDE_STARTUP_TYPE STREQUAL "IN_EDITOR" )
    message("Target is an editor build.")
    add_compile_definitions( _START_IN_EDITOR )
endif()

Toggle_Available_Vector_Extensions()

if( MSVC_COMPILER OR CLANG_MSVC_FRONTEND )
    set( CMAKE_DEBUG_PREFIX /D )
    set( CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} /O2" )
    set( CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /O2" )

    add_compile_definitions( _DISABLE_STRING_ANNOTATION )
    add_compile_definitions( _DISABLE_VECTOR_ANNOTATION )
    add_compile_definitions( _DISABLE_OPTIONAL_ANNOTATION )
    add_compile_definitions( _CRT_SECURE_NO_WARNINGS )
    if ( DIVIDE_ITERATOR_DEBUG_OFF )
        # Hardening keeps the bounds checks on std::array, span, string_view and string, which are most of our standard
        # containers (the rest are EASTL), without iterator debugging's ABI change or its global lock.
        add_compile_definitions( $<$<CONFIG:Debug>:_ITERATOR_DEBUG_LEVEL=0> $<$<CONFIG:Debug>:_MSVC_STL_HARDENING=1> )
    endif()

    add_compile_options(
        $<$<COMPILE_LANGUAGE:C,CXX>:/Zm256>
        $<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>
        $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
    )

    set(MSVC_DEBUG_COMPILE_OPTIONS
        $<$<CONFIG:Debug>:/Od>
    )

    set(MSVC_DEBUG_LINK_OPTIONS
        $<$<CONFIG:Debug>:/DEBUG>
        $<$<CONFIG:Debug>:/INCREMENTAL:YES>
        $<$<CONFIG:Debug>:/OPT:NOREF>
    )

    set(MSVC_RELWITHDEBINFO_COMPILE_OPTIONS
        $<$<CONFIG:RelWithDebInfo>:/Ox>
    )

    set(MSVC_RELWITHDEBINFO_LINK_OPTIONS
        $<$<CONFIG:RelWithDebInfo>:/OPT:REF>
        $<$<CONFIG:RelWithDebInfo>:/DEBUG>
        $<$<CONFIG:RelWithDebInfo>:/INCREMENTAL:NO>
    )

    set(MSVC_RELEASE_COMPILE_OPTIONS
        $<$<CONFIG:Release>:/Ox>
        $<$<CONFIG:Release>:/Ob2>
        $<$<CONFIG:Release>:/Oi>
        $<$<CONFIG:Release>:/Ot>
        $<$<CONFIG:Release>:/Oy>
        $<$<CONFIG:Release>:/GL>
    )

    set(MSVC_RELEASE_LINK_OPTIONS
        $<$<CONFIG:Release>:/LTCG>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/INCREMENTAL:NO>
    )

    if(MSVC_COMPILER)
        add_compile_options(
            $<$<CONFIG:Debug>:/d2Obforceinline>
        )

        add_compile_options( /EHsc )

        # RelWithDebInfo: either dynamic-deopt mode or LTCG mode
        if (ENABLE_DYNAMIC_DEOPTIMISATION AND NOT RUN_ASAN AND NOT RUN_UBSAN AND NOT IS_GITHUB_ACTIONS)
            list(APPEND MSVC_RELWITHDEBINFO_COMPILE_OPTIONS
                $<$<CONFIG:RelWithDebInfo>:/GL->
                $<$<CONFIG:RelWithDebInfo>:/dynamicdeopt>
            )
            list(APPEND MSVC_RELWITHDEBINFO_LINK_OPTIONS
                $<$<CONFIG:RelWithDebInfo>:/dynamicdeopt>
                $<$<CONFIG:RelWithDebInfo>:/OPT:NOICF>
            )
        else()
            list(APPEND MSVC_RELWITHDEBINFO_COMPILE_OPTIONS
                $<$<CONFIG:RelWithDebInfo>:/GL>
            )
            list(APPEND MSVC_RELWITHDEBINFO_LINK_OPTIONS
                $<$<CONFIG:RelWithDebInfo>:/LTCG>
                $<$<CONFIG:RelWithDebInfo>:/OPT:ICF>
            )
        endif()
    endif()

    if( ENABLE_FUNCTION_PROFILING )
        list(APPEND MSVC_RELWITHDEBINFO_LINK_OPTIONS $<$<CONFIG:RelWithDebInfo>:/PROFILE>)
    endif()

    foreach(_t IN LISTS APP_BUILD_TARGETS)
        if(TARGET ${_t})
            target_compile_options(${_t} PRIVATE ${MSVC_DEBUG_COMPILE_OPTIONS} ${MSVC_RELEASE_COMPILE_OPTIONS} ${MSVC_RELWITHDEBINFO_COMPILE_OPTIONS})
            target_link_options(${_t} PRIVATE ${MSVC_DEBUG_LINK_OPTIONS} ${MSVC_RELEASE_LINK_OPTIONS} ${MSVC_RELWITHDEBINFO_LINK_OPTIONS})
        endif()
    endforeach()

    set( CMAKE_VS_JUST_MY_CODE_DEBUGGING $<IF:$<AND:$<CONFIG:Debug>,$<BOOL:${ENABLE_JUST_MY_CODE}>>,ON,OFF> )

    if( SHOW_CONSOLE_WINDOW )
        add_compile_definitions( SHOW_CONSOLE_WINDOW )
    endif()

else() #MSVC_COMPILER

    #non-MSVC frontends (regular clang/gcc)
    set( CMAKE_DEBUG_PREFIX -D )
    set( CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -g -O0" )
    set( CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} -g -O3" )
    set( CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -g0 -O3" )

endif() #MSVC_COMPILER

set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} ${CMAKE_DEBUG_PREFIX}_DEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} ${CMAKE_DEBUG_PREFIX}_RELEASE")
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} ${CMAKE_DEBUG_PREFIX}_PROFILE")

if(BUILD_TESTING_INTERNAL)
    add_compile_definitions( ENABLE_UNIT_TESTING )
    list(APPEND CMAKE_CTEST_ARGUMENTS "--output-on-failure")
    include(CTest)
    enable_testing()
endif()

add_subdirectory(Source)

set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY VS_STARTUP_PROJECT Divide-Framework)

if( PRINT_ALL_CMAKE_VARIABLES )
    get_cmake_property(_variableNames VARIABLES)
    list (SORT _variableNames)
    foreach (_variableName ${_variableNames})
        message("${_variableName}=${${_variableName}}")
    endforeach()

    foreach(flag ${Vc_ARCHITECTURE_FLAGS})
      message("Architecture flag: " ${flag})
    endforeach()
endif()

message("Extra definitions used for compilation: ")
get_directory_property(_DIR_DEFS COMPILE_DEFINITIONS)
if(_DIR_DEFS)
    message(STATUS "Directory COMPILE_DEFINITIONS:")
  foreach(_d IN LISTS _DIR_DEFS)
    message(STATUS "  ${_d}")
  endforeach()
endif()
