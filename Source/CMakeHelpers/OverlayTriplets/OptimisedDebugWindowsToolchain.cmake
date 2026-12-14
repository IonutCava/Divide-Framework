# Copyright (c) 2026 DIVIDE-Studio
# vcpkg's Windows toolchain with an optimised Debug configuration. The Debug runtime (/MDd) and its iterator debugging
# level stay, so these libraries keep the ABI the Debug engine links against; only /Od, /Ob0 and /RTC1 are replaced.
# vcpkg's toolchain sets these cache entries without FORCE, so the values set here win.
set(CMAKE_CXX_FLAGS_DEBUG "/MDd /Z7 /O2 /Ob2 ${VCPKG_CXX_FLAGS_DEBUG}" CACHE STRING "")
set(CMAKE_C_FLAGS_DEBUG "/MDd /Z7 /O2 /Ob2 ${VCPKG_C_FLAGS_DEBUG}" CACHE STRING "")

list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES _VCPKG_ROOT_DIR)
include("${_VCPKG_ROOT_DIR}/scripts/toolchains/windows.cmake")
