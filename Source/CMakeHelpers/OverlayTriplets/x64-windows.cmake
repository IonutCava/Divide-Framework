# Copyright (c) 2026 DIVIDE-Studio
# vcpkg's x64-windows triplet, plus optimised Debug builds of the ports that dominate scene load in a Debug engine.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_PROVIDED_FORTRAN ON)

if(PORT MATCHES "^(assimp|meshoptimizer|basisu|glslang|spirv-tools)$")
    set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/OptimisedDebugWindowsToolchain.cmake")
    # A chainloaded toolchain turns this off by default, and the port build then cannot find the compiler.
    set(VCPKG_LOAD_VCVARS_ENV ON)
endif()
