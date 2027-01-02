---
name: divide-smoke
description: Run a Divide scene smoke check or full acceptance, select the right project, interpret results and handle a supervised renderer failure on Windows or use direct smoke mode on Linux and macOS.
---

<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Validate a scene

Choose the smallest scene that exercises the change. Check its [project data](../../../Projects/) and [scene code](../../../Source/Scenes/) for motion, randomness, lighting and startup camera. Match the project and scene names exactly.

| Project | Useful scenes |
|---|---|
| [Rendering Experiments](../../../Projects/Rendering%20Experiments/Scenes/) | `TestPBR`, `TestLegacyMaterials`, `TestGLTF`, `TestReflections`, `LightEngine` for clustered lights, [LocalEmitters](../../../Projects/Rendering%20Experiments/Scenes/LocalEmitters/) with its [fixed camera](../../../Tools/Smoke/CameraTracks/local-emitters.camtrack) for local shadows, [ShadowContacts](../../../Projects/Rendering%20Experiments/Scenes/ShadowContacts/) for leaks, [TestDecals](../divide-visual-debug/SKILL.md#clustered-decals) for decal culling, `TestOIT` for transparency, `TestHighlights` for outlines, `TestDepthPrecision` for depth precision at range, `TestRain` for wet surfaces, `test-particles` and `test-particles-stress` |
| [Feature Tests](../../../Projects/Feature%20Tests/Scenes/) | `TestPhysics`, `TestNavigation`, `TestSceneBuilder`, which holds one of every node in the editor's add menu, and [TestPlacement](../../../Source/Scenes/TestPlacement/TestPlacement.cpp) for vegetation placement by rules, with its [case views](../../../Tools/Smoke/CameraTracks/test-placement.camtrack). Leave its simulation running: it logs an error for every placement case that fails |
| [Games](../../../Projects/Games/Scenes/) | `WarScene` for general coverage |

### Local emitter comparisons

For [LightEngine](../../../Projects/Rendering%20Experiments/Scenes/LightEngine/), leave simulation running for the scripting check. The opening camera faces the point, spot and area stages from left to right. The [stage track](../../../Tools/Smoke/CameraTracks/light-engine-shadows.camtrack) holds each close-up for a second. Keep the receivers beyond the animated grid's maximum reach, including orbit radius and light range.

Use the fixed camera with frozen simulation, manual exposure 1, tone mapping off and bloom, god rays and volumetric scattering disabled. Keep the single [emitter](../../../Projects/Rendering%20Experiments/Scenes/LocalEmitters/nodes/ROOT_Emitter.xml) and compare **Hard**, **Low** and **High** under **Local Shadows**. Check the short box for contact detail, the tall box for leaks and the walls for cube seams. For a direct-only reference use the panel underside as the only emitter.

For leaks, use [ShadowContacts](../../../Projects/Rendering%20Experiments/Scenes/ShadowContacts/) with the [fixed camera](../../../Tools/Smoke/CameraTracks/shadow-contacts.camtrack) and the same direct-only settings. From left to right, compare a thin wall, an inside corner and overlapping blockers. All three front faces meet the floor at Z = 0. Compare Hard, Low and High against a scratch copy with `Is__Shadow__Caster` disabled on the emitter. Check the contact line separately from the penumbra. For a fully blocked floor sample, rays to all four emitter corners must cross the same solid wall face. To isolate overlap, move only `RearBlocker` beyond light range in a scratch copy. Adding it back should leave the fully blocked region behind the front wall dark. Compare at fixed exposure with a tolerance of four display levels per pixel. Exclude silhouettes and the axes overlay.

For the ShadowContacts and LightEngine motion checks below, note the current `rendering.postFX.motionBlur.velocityScale` in the tracked `Config/Config.xml` and temporarily set it to zero. Restore just that value after each run, before staging any changes.

For camera-dependent leaks, replay the [contact track](../../../Tools/Smoke/CameraTracks/shadow-contact-motion.camtrack) in ShadowContacts on Vulkan with `-FreezeSimulation -CameraStepUS 20000 -DiagnosticPresents 220 -CaptureRange 21-210 -CaptureEvery 1`. Compare frames 21–120 and 131–210 separately. Skip the transition between them. Track fixed floor points through the camera poses, excluding silhouettes and the axes. Check frame-to-frame changes and absolute brightness against the front-wall-only control. A steady leak can pass a motion check.

To check motion, use the [local shadow track](../../../Tools/Smoke/CameraTracks/local-shadow-motion.camtrack) in LightEngine with `-CameraStepUS 20000 -DiagnosticPresents 150 -CaptureRange 21-145 -CaptureEvery 1` on Vulkan. Leave the simulation running for the binding check. Compare the three lateral moves, the approach and the grazing pass separately using the frame ranges in the track. Exclude the moving grid, axes and camera cuts. Track the same points on the receiver plane as the camera moves. Check both sample budgets. OpenGL accepts the same capture switches.

To isolate light motion, hold the area camera and use a scratch copy of the scene script. Move `AreaEmitter` and `AreaLamp` together along local X from -1.5 to +1.5 m relative to their starting positions. Compare by lamp position because the number of simulation steps per present can vary. Inspect the tower's left face at the positive end for grazing self-shadow and the floor for detached contacts.

To check spotlight motion in a scratch copy of LightEngine, hold the camera and tower still. Tilt the ceiling beam across vertical in equal steps about the stage Z axis. Turn it about its own axis separately. Repeat with the stage parent rotated 180 degrees about Z, elevated above the ground, and the camera looking up from below. Compare adjacent steps in the same soft edge inside the cone for both sample budgets. Match OpenGL captures by angle because simulation ticks per present vary.

For punctual controls, replace the rectangle fields in a scratch scene with intensity 1.25 and compare shadow source radii 0 and 0.55. Repeat with the same transform and a spot light with 37 degrees inner and 44 degrees outer cutoff. Leave geometry and shadow bias fixed.

## Windows

Run the [supervisor](../../../Tools/Smoke/FrameworkSmokeTest.ps1) from the repository root. Both backends require x64 MSVC and `VULKAN_SDK` with headers and the loader library. Install WinDbg for optional CDB capture. Use one absolute output root outside the checkout per investigation and configuration. Keep the same root through repairs.

Windows supervisors under the same user share a GPU queue across worktrees and backends. Invoke each supervisor directly. A wrapper holding the same GPU lock would deadlock. Builds and CPU tests can overlap across checkouts. The timeline reports the queue position before the renderer timeout starts. After cancelling a wait, rerun with the same output root. If a GPU recovery is pending, resume the reported investigation first. Standalone renderers do not join the queue.

```powershell
$root = Join-Path $env:TEMP ("divide-" + [guid]::NewGuid())
$run = @{
    OutputRoot = $root
    Backend = 'Vulkan'
    Project = 'Games'
    Scene = 'WarScene'
}
.\Tools\Smoke\FrameworkSmokeTest.ps1 @run -DiagnosticPresents 60
```

- For a first run on an unfamiliar machine, check the debugger and process supervision with `.\Tools\Smoke\FrameworkSmokeTest.ps1 @run -PreflightOnly` before the diagnostic. Preflight alone provides no rendering evidence. Diagnostics reuse a pass of these checks from the last 24 hours while the supervisor, its fixture, the debugger, toolset, PowerShell and Windows build are unchanged. Preflight, full acceptance and the run after a failed attempt with the same inputs always repeat them. `timeline.log` and `environment.json` record a reused pass.
- Require exit 0 and a completion entry for the current run in `timeline.log`. A successful diagnostic leaves `state.json` at `needs_fix` because full acceptance is outstanding. Inspect `scene.png` and `editor.png` in the recorded attempt directory. The supervisor's focused tests do not cover the full [test suite](../divide-build-test/SKILL.md).
- To end a run early by hand, quit from the editor and confirm with Yes. The supervisor then exits 3 with `state.json` at `stopped_by_user` (or `stopped_no_progress` during an approved stalled diagnostic) and no GPU recovery. Rerun with the same root to continue. Closing the window any other way counts as an unexpected exit.
- For full acceptance run `.\Tools\Smoke\FrameworkSmokeTest.ps1 @run -MinimumPresents 300` without diagnostic switches. Confirm `success` in `state.json`. Use `-Revalidate` to repeat after changing a previously accepted build.
- For an OpenGL comparison use a separate root, `-Backend OpenGL` and `-ExpectedGPU` with the 32 hexadecimal digits after `GPU uuid=` in the Vulkan attempt's `events.log`. Keep the scene, camera, resolution and settings matched.

Smoke runs use shared settings and layout from `Config/`. They skip personal overrides, saves and layout writes.
Vulkan validates the GPU preference in the shared configuration. Keep supervised evidence outside the checkout.

## Session check without a graphics card

The None backend [runs a session without pictures](../../../Docs/Decisions/0064-sessions-without-rendering.md). Its smoke checks that the scene loads, the simulation runs the requested ticks, the exit is clean and the error log is empty. It compiles no shaders and records no commands, so **it never counts as a render smoke, the pre-PR quick smoke or an acceptance run**.

```powershell
.\Tools\Smoke\FrameworkSmokeTest.ps1 -OutputRoot $root -Backend None -Project Games -Scene WarScene -DiagnosticPresents 300
```

- `-DiagnosticPresents` counts simulation ticks here. The runner refuses options for pictures, graphics cards or acceptance. `-Music` (`--smokeMusic`) is allowed.
- It takes no place in the GPU queue, and no supervisor in another checkout waits for it. It can run at any time, but not beside another run or an editor from the same checkout, because they share the build and the logs. A second supervisor in the same checkout waits for the first.
- It still loads the processor, so keep it away from performance runs. Use a separate output root.
- Require exit 0 and the `session check completed` entry in `timeline.log`.

## API validation

Smoke runs pin three [render API validation](../../../Docs/Decisions/0024-render-api-validation.md) features instead of reading them from `Config/Config.xml`. Change them for one run:

| Supervisor | Direct mode | Default | Notes |
|---|---|---|---|
| `-BestPractices On\|Off` | `--smokeBestPractices=on\|off` | on | `Off` needs `-DiagnosticPresents` |
| `-SyncValidation On\|Off` | `--smokeSyncValidation=on\|off` | on | Vulkan only; `Off` needs `-DiagnosticPresents` |
| `-SyncDebugOutput On\|Off` | `--smokeSyncDebugOutput=on\|off` | off | OpenGL only |

- Full acceptance keeps best practices and synchronization validation on. None of these combine with `-PerfMode`, which turns all API validation off. Direct mode also rejects duplicates, values other than `on` or `off`, and an option for the other backend.
- When a run only has to produce pictures, add `-CaptureOnly` to a diagnostic with `-CaptureRange` or `-CaptureEvery`. It turns best practices and synchronization validation off and says so in `timeline.log` and `environment.json`. It never counts as a smoke check.
- For a quicker Vulkan check with core validation only, add `-BestPractices Off -SyncValidation Off` to a diagnostic run. Such a run does not count as the pre-PR quick smoke, which keeps the defaults.
- The `START` line in `events.log` and `environment.json` record what the run used as `bestPractices`, `syncValidation` and `syncDebugOutput`; a feature that does not apply to the backend is recorded as off. `assertOnRenderAPIError` from `Config/Config.xml` still makes OpenGL output synchronous, which `syncDebugOutput` does not show.
- `--disableRenderAPIDebugging` turns all render API validation off for an ordinary launch; smoke runs reject it.

## Failure and recovery

If the supervisor reports an incomplete GPU recovery, resume the indicated output root with its original options. If a Vulkan crash preceded device reporting, confirm the affected GPU's UUID from the device logs and add `-RecoveryGPU <32 hex digits>` only when the pending recovery has no recorded UUID. Never guess a device. Restore a missing `VulkanRecoveryProbe.exe` at the reported path from the same build. If the device cannot be identified, stop and report the missing evidence. Leave the shared recovery marker in place until the probe succeeds.

Read the first failure in `timeline.log`, the attempt's `events.log`, `failure.txt` and debugger output where present. Check `Output/Logs/errors.log` and `Output/Logs/console.log`. Keep evidence local. Diagnose before retrying, and compare the first failure and present count with the previous attempt.

After device loss, a reset or a suspected hang, require the supervisor's [recovery probe](../../../Tools/Diagnostics/VulkanRecoveryProbe.cpp) to verify progress on the same GPU before another launch. Honour stop states and request explicit user approval when the runner requires it. Never bypass a stop with another root, raise the attempt budget to evade it or terminate unrelated applications.

## Linux and macOS

Build the Debug editor using the [Linux](../../../README.md#linux) or [macOS](../../../README.md#macos) instructions. Run from the checkout root with a fresh empty absolute output directory. Substitute the configure preset on other hosts.

```sh
output=$(mktemp -d /tmp/divide-smoke.XXXXXXXX)
./Output/Build/linux-gcc-editor/bin/Debug/Divide-Framework \
  --frameworkSmokeTest=Vulkan --smokeOutput="$output" --smokeRun=scene-check \
  --smokeFrames=60 --smokeProject=Games --smokeScene=WarScene
```

Require a clean exit and `RESULT status=success` in `events.log` with at least the requested presents. Use at least 300 for acceptance. [Direct mode](../../../Source/Core/RenderSmokeTest.cpp) lacks Windows supervision, debugger capture and recovery.

For the [session check](#session-check-without-a-graphics-card), use `--frameworkSmokeTest=None`, where `--smokeFrames` counts simulation ticks. It needs no GPU. On a machine without a screen, set `SDL_VIDEO_DRIVER=offscreen`. Direct mode does not read the log, so also require an empty `Output/Logs/errors.log`.
