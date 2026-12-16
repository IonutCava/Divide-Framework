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

Run the [supervisor](../../../Tools/FrameworkSmokeTest.ps1) from the repository root. Both backends require x64 MSVC and `VULKAN_SDK` with headers and the loader library. Install WinDbg for optional CDB capture. Use one absolute output root outside the checkout per investigation and configuration. Keep the same root through repairs.

Windows supervisors under the same user share a GPU queue across worktrees and backends. Invoke each supervisor directly. A wrapper holding the same GPU lock would deadlock. Builds and CPU tests can overlap across checkouts. The timeline reports the queue position before the renderer timeout starts. After cancelling a wait, rerun with the same output root. If a GPU recovery is pending, resume the reported investigation first. Standalone renderers do not join the queue.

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

## API validation

Smoke runs pin three [render API validation](../../../docs/decisions/0024-render-api-validation.md) features instead of reading them from `XML/config.xml`. Change them for one run:

| Supervisor | Direct mode | Default | Notes |
|---|---|---|---|
| `-BestPractices On\|Off` | `--smokeBestPractices=on\|off` | on | `Off` needs `-DiagnosticPresents` |
| `-SyncValidation On\|Off` | `--smokeSyncValidation=on\|off` | on | Vulkan only; `Off` needs `-DiagnosticPresents` |
| `-SyncDebugOutput On\|Off` | `--smokeSyncDebugOutput=on\|off` | off | OpenGL only |

- Full acceptance keeps best practices and synchronization validation on. None of these combine with `-PerfMode`, which turns all API validation off. Direct mode also rejects duplicates, values other than `on` or `off`, and an option for the other backend.
- For a quicker Vulkan check with core validation only, add `-BestPractices Off -SyncValidation Off` to a diagnostic run. Such a run does not count as the pre-PR quick smoke, which keeps the defaults.
- The `START` line in `events.log` and `environment.json` record what the run used as `bestPractices`, `syncValidation` and `syncDebugOutput`; a feature that does not apply to the backend is recorded as off. `assertOnRenderAPIError` from `config.xml` still makes OpenGL output synchronous, which `syncDebugOutput` does not show.
- `--disableRenderAPIDebugging` turns all render API validation off for an ordinary launch; smoke runs reject it.

## Failure and recovery

If the supervisor reports an incomplete GPU recovery, resume the indicated output root with its original options. If a Vulkan crash preceded device reporting, confirm the affected GPU's UUID from the device logs and add `-RecoveryGPU <32 hex digits>` only when the pending recovery has no recorded UUID. Never guess a device. Restore a missing `VulkanRecoveryProbe.exe` at the reported path from the same build. If the device cannot be identified, stop and report the missing evidence. Leave the shared recovery marker in place until the probe succeeds.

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
