# Copyright (c) 2026 DIVIDE-Studio
cmake_minimum_required(VERSION 3.29.2)

# All presets and the docs target share the same HTML output directory.
file(LOCK "${CMAKE_CURRENT_LIST_DIR}/../../Output/Doxygen/html/.doxygen.lock" TIMEOUT 120)
execute_process(COMMAND "${DOXYGEN}" "${DOXYFILE}" COMMAND_ERROR_IS_FATAL ANY)
