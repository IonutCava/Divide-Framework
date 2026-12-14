# Copyright (c) 2026 DIVIDE-Studio
# The x64-windows overlay triplet with MSVC iterator debugging off in Debug builds. Debug iterator checks take a
# process-wide lock (std::_Lockit) on many container operations, which serialises multithreaded asset import.
# Used when the engine is configured with DIVIDE_DEBUG_ITERATORS=OFF.
include("${CMAKE_CURRENT_LIST_DIR}/x64-windows.cmake")

set(VCPKG_C_FLAGS_DEBUG "${VCPKG_C_FLAGS_DEBUG} /D_ITERATOR_DEBUG_LEVEL=0")
set(VCPKG_CXX_FLAGS_DEBUG "${VCPKG_CXX_FLAGS_DEBUG} /D_ITERATOR_DEBUG_LEVEL=0")
