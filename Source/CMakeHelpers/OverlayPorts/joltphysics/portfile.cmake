# Copyright (c) 2026 DIVIDE-Studio
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO jrouwe/JoltPhysics
    REF "v${VERSION}"
    SHA512 bc6f2436bef91a6ffd09eee98186be645f6e9a9b3f65a7a645abf00432ac40ada03320c1fe946661817a94eda372cf8d88e4889991cdd25f1c16ecf9a4486677
    HEAD_REF master
    PATCHES
        fix-fast-math-sign-flips.patch
)

set(JOLT_QUAT_SOURCE "${SOURCE_PATH}/Jolt/Math/Quat.inl")
set(JOLT_QUAT_SIGN_MASK "_mm_xor_ps(_mm_set_ps(-0.0f, 0.0f, 0.0f, 0.0f), m3)")
vcpkg_replace_string(
    "${JOLT_QUAT_SOURCE}"
    "${JOLT_QUAT_SIGN_MASK}"
    "_mm_xor_ps(UVec4(0u, 0u, 0u, 0x80000000u).ReinterpretAsFloat().mValue, m3)"
)
file(READ "${JOLT_QUAT_SOURCE}" JOLT_QUAT_SOURCE_CONTENTS)
string(FIND "${JOLT_QUAT_SOURCE_CONTENTS}" "${JOLT_QUAT_SIGN_MASK}" JOLT_QUAT_SIGN_MASK_POSITION)
if(NOT JOLT_QUAT_SIGN_MASK_POSITION EQUAL -1)
    message(FATAL_ERROR "Failed to replace Jolt quaternion sign masks in Quat.inl")
endif()

set(JOLT_MSVC_ARCH_GATE [=[if ("${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x86" OR "${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x64")]=])
vcpkg_replace_string(
    "${SOURCE_PATH}/Jolt/Jolt.cmake"
    "${JOLT_MSVC_ARCH_GATE}"
    [=[string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" JOLT_SYSTEM_PROCESSOR)
	if ("${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x86" OR "${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x64" OR "${JOLT_SYSTEM_PROCESSOR}" MATCHES "^(amd64|x86_64|x86|i.86)$")]=]
)
file(READ "${SOURCE_PATH}/Jolt/Jolt.cmake" JOLT_CMAKE_SOURCE_CONTENTS)
string(FIND "${JOLT_CMAKE_SOURCE_CONTENTS}" "${JOLT_MSVC_ARCH_GATE}" JOLT_MSVC_ARCH_GATE_POSITION)
if(NOT JOLT_MSVC_ARCH_GATE_POSITION EQUAL -1)
    message(FATAL_ERROR "Failed to update Jolt's MSVC architecture gate")
endif()

string(COMPARE EQUAL "${VCPKG_CRT_LINKAGE}" "static" USE_STATIC_CRT)

vcpkg_check_features(OUT_FEATURE_OPTIONS FEATURE_OPTIONS
    FEATURES
        asserts                     USE_ASSERTS
        debugrenderer               DEBUG_RENDERER_IN_DEBUG_AND_RELEASE
        disable-custom-allocator    DISABLE_CUSTOM_ALLOCATOR
        double-precision            DOUBLE_PRECISION
        exceptions                  CPP_EXCEPTIONS_ENABLED
        object-stream               ENABLE_OBJECT_STREAM
        profiler                    PROFILER_IN_DEBUG_AND_RELEASE
        rtti                        CPP_RTTI_ENABLED
        std-vector                  USE_STD_VECTOR
        floating-point-exceptions   FLOATING_POINT_EXCEPTIONS_ENABLED
)

include("${CMAKE_CURRENT_LIST_DIR}/simd-options.cmake")
divide_jolt_simd_options("${FEATURES}" "${VCPKG_TARGET_ARCHITECTURE}" SIMD_OPTIONS)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}/Build"
    OPTIONS
        -DTARGET_UNIT_TESTS=OFF
        -DTARGET_HELLO_WORLD=OFF
        -DTARGET_PERFORMANCE_TEST=OFF
        -DTARGET_SAMPLES=OFF
        -DTARGET_VIEWER=OFF
        -DCROSS_PLATFORM_DETERMINISTIC=OFF
        -DINTERPROCEDURAL_OPTIMIZATION=OFF
        -DUSE_STATIC_MSVC_RUNTIME_LIBRARY=${USE_STATIC_CRT}
        -DENABLE_ALL_WARNINGS=OFF
        -DOVERRIDE_CXX_FLAGS=OFF
        -DJPH_USE_DX12=OFF
        -DJPH_USE_VK=OFF
        -DJPH_USE_MTL=OFF
        ${SIMD_OPTIONS}
        ${FEATURE_OPTIONS}
    OPTIONS_RELEASE
        -DGENERATE_DEBUG_SYMBOLS=OFF
)

vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_fixup_pkgconfig()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
vcpkg_cmake_config_fixup(PACKAGE_NAME Jolt CONFIG_PATH "lib/cmake/Jolt")

if(VCPKG_LIBRARY_LINKAGE STREQUAL "dynamic")
    vcpkg_replace_string(
        "${CURRENT_PACKAGES_DIR}/include/Jolt/Core/Core.h"
        "#pragma once"
        [=[#pragma once

#ifndef JPH_SHARED_LIBRARY
#define JPH_SHARED_LIBRARY
#endif
//#ifndef JPH_FLOATING_POINT_EXCEPTIONS_ENABLED
//#define JPH_FLOATING_POINT_EXCEPTIONS_ENABLED
//#endif
#ifndef JPH_USE_CPU_COMPUTE
#define JPH_USE_CPU_COMPUTE
#endif
#ifndef JPH_OBJECT_STREAM
#define JPH_OBJECT_STREAM
#endif]=]
    )
endif()

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
