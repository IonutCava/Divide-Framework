---
name: divide-smoke
description: Run a Divide scene smoke check or full acceptance, select the right project, interpret results and handle a supervised renderer failure on Windows or use direct smoke mode on Linux and macOS.
---

<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Validate a scene

Choose the smallest scene that exercises the change. Check its [project data](../../../Projects/) and [scene code](../../../Source/Scenes/) for motion, randomness, lighting and startup camera. Match the project and scene names exactly.

| Project | Useful scenes |
|---|---|
| [Rendering Experiments](../../../Projects/Rendering%20Experiments/Scenes/) | `TestPBR`, `TestLegacyMaterials`, `TestGLTF`, `TestReflections`, `LightEngine` for clustered lights, [TestDecals](../divide-visual-debug/SKILL.md#clustered-decals) for decal culling, `TestOIT` for transparency, `TestDepthPrecision` for depth precision at range, `test-particles` and `test-particles-stress` |
| [Feature Tests](../../../Projects/Feature%20Tests/Scenes/) | `TestPhysics` and `TestNavigation` |
| [Games](../../../Projects/Games/Scenes/) | `WarScene` for general coverage |

## Windows

Run the [supervisor](../../../Tools/FrameworkSmokeTest.ps1) from the repository root. Both backends require x64 MSVC and `VULKAN_SDK` with headers and the loader library. Install WinDbg for optional CDB capture. Use one absolute output root outside the checkout per investigation and configuration. Keep the same root through repairs. Run one renderer at a time.

```powershell
$root = Join-Path $env:TEMP ("divide-" + [guid]::NewGuid())
$run = @{
    OutputRoot = $root
    Backend = 'Vulkan'
    Project = 'Games'
    Scene = 'WarScene'
}
.\Tools\FrameworkSmokeTest.ps1 @run -DiagnosticPresents 60
```

- For a first run on an unfamiliar machine, check the debugger and process supervision with `.\Tools\FrameworkSmokeTest.ps1 @run -PreflightOnly` before the diagnostic. Preflight alone provides no rendering evidence.
- Require exit 0 and a completion entry for the current run in `timeline.log`. A successful diagnostic leaves `state.json` at `needs_fix` because full acceptance is outstanding. Inspect `scene.png` and `editor.png` in the recorded attempt directory. The supervisor's focused tests do not cover the full [test suite](../divide-build-test/SKILL.md).
- For full acceptance run `.\Tools\FrameworkSmokeTest.ps1 @run -MinimumPresents 300` without diagnostic switches. Confirm `success` in `state.json`. Use `-Revalidate` to repeat after changing a previously accepted build.
- For an OpenGL comparison use a separate root, `-Backend OpenGL` and `-ExpectedGPU` with the 32 hexadecimal digits after `GPU uuid=` in the Vulkan attempt's `events.log`. Keep the scene, camera, resolution and settings matched.

## Failure and recovery

Read the first failure in `timeline.log`, the attempt's `events.log`, `failure.txt` and debugger output where present. Check `Logs/errors.log` and `Logs/console.log`. Keep evidence local. Diagnose before retrying, and compare the first failure and present count with the previous attempt.

After device loss, a reset or a suspected hang, require the supervisor's [recovery probe](../../../Tools/VulkanRecoveryProbe.cpp) to verify progress on the same GPU before another launch. Honour stop states and request explicit user approval when the runner requires it. Never bypass a stop with another root, raise the attempt budget to evade it or terminate unrelated applications.

## Linux and macOS

Build the Debug editor using the [Linux](../../../README.md#linux) or [macOS](../../../README.md#macos) instructions. Run from the checkout root with a fresh empty absolute output directory. Substitute the configure preset on other hosts.

```sh
output=$(mktemp -d /tmp/divide-smoke.XXXXXXXX)
./out/build/linux-gcc-editor/bin/Debug/Divide-Framework \
  --frameworkSmokeTest=Vulkan --smokeOutput="$output" --smokeRun=scene-check \
  --smokeFrames=60 --smokeProject=Games --smokeScene=WarScene
```

Require a clean exit and `RESULT status=success` in `events.log` with at least the requested presents. Use at least 300 for acceptance. [Direct mode](../../../Source/Core/RenderSmokeTest.cpp) lacks Windows supervision, debugger capture and recovery.
