---
name: divide-build-test
description: Configure Divide-Framework, choose the smallest CMake target and run focused Catch2 or CTest checks for engine, platform or launcher changes.
---

<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Build and test Divide

Run from the repository root. On Windows use a developer shell with the selected toolchain and Ninja on `PATH`. Check that `cmake --version` reports 4.2 or newer, then check the remaining [build prerequisites](../../../README.md#how-to-build--run) and `git submodule status --recursive`. Initialise missing submodules with `git submodule update --init --recursive`.

1. Use `cmake --list-presets=all` and [CMakePresets.json](../../../CMakePresets.json) to match the configure preset and configuration of the build and test presets. Configure a fresh tree or refresh it after changing settings.
2. Check the [target definitions](../../../Source/CMakeLists.txt). Build `Divide-Framework` for the engine executable, `Divide-Project-Manager` for the launcher, `Divide-Test-Engine` for core tests or `Divide-Test-Platform` for OS wrappers.
3. Select cases using the owning [test source](../../../Source/UnitTests/). Run from the checkout root so fixtures resolve. For example, to exercise frame arenas on Windows:

```powershell
cmake --preset windows-msvc-editor
cmake --build --preset windows-msvc-debug-editor --target Divide-Test-Engine
.\Output\Build\windows-msvc-editor\bin\Debug\Divide-Test-Engine.exe "[frame-arena]"
```

Stop on a failed command. Catch2 accepts tags directly. CTest filters **case names**. List matches before relying on a filter, and fail on an empty selection.

```sh
ctest --preset test-windows-msvc-debug-editor -N -R LinearArena
ctest --preset test-windows-msvc-debug-editor -R LinearArena --no-tests=error --output-on-failure
```

Build both test targets before running the full preset without `-R`. If discovery is disabled, including Windows clang-cl sanitizer builds, run the matching test binaries directly. Check `BUILD_TESTING_INTERNAL` if targets are missing.

Report the preset, targets, filters, counts and skipped checks. Use the [smoke skill](../divide-smoke/SKILL.md) for device, content and PR validation.
