---
name: divide-profile
description: Measure Divide renderer CPU and GPU costs, collect supervised Optick CPU traces or diagnose the mid-frame allocation gate.
---

<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Profile Divide

Establish a [validated smoke run](../divide-smoke/SKILL.md) first. Copy its PowerShell `$run` settings and use separate output roots for Release timing, Debug allocation reports and Debug allocation gates. Reuse each root for its own repeat runs. Match GPU, backend, resolution, scene, camera, MSAA, enabled features and cache warmth. Separate startup from steady state and Debug from Release. Check images and visible counts so missing work cannot masquerade as a speedup.

## Frame time

```powershell
$perf = $run.Clone()
$perf.OutputRoot = $run.OutputRoot + '-release-perf'
.\Tools\Smoke\FrameworkSmokeTest.ps1 @perf -DiagnosticPresents 600 -Configuration Release -PerfMode
```

- Use comparable repeated runs. `-PerfMode` disables API validation, so keep a separate validation run. Inspect `[PerfMetrics]` in the captured logs. Compare frame distributions and account for warm-up.
- For decals, compare `[DecalMetrics]` across matched views. It is printed only under `-PerfMode`, and only `active`, `visible` and `capped` carry data until runtime spawning exists. Check per-view limits separately from [cluster overflow](../divide-visual-debug/SKILL.md#clustered-decals).
- `[PerfMetrics] mainThreadMS` splits the main thread's frame into [phases](../../../Source/Core/Time/Headers/MainThreadTimings.h) that never overlap. `inputAge` is the time from reading the input a frame uses until the GPU finishes that frame. Compare both before and after any change to threading or frame pacing.
- Add `-GpuScopeTimings` in a separate matched run for GPU pass costs. CPU scopes include waits and driver work. Parallel stage durations overlap. Never sum them as frame latency.
- Add `-LogicalCores 8` to measure as a CPU with 8 threads. It limits the engine to the first 8 threads of this machine and sizes the task and physics pools to match. Core speed and cache size stay those of this machine.
- To investigate first-use stalls, use a separate Vulkan diagnostic with `-TracePipelines` and compare warm-up counters across reveal. Keep driver-cache warmth distinct from engine-cache warmth.

## CPU call sites

For a long instrumented Windows diagnostic, run the [Optick capture helper](../../../Tools/Profiling/Optick/optick_capture.py) in another terminal. Set `$root` to the active supervisor output directory. Verify the new attempt and available disk space first.

```powershell
$state = Get-Content -Raw -LiteralPath (Join-Path $root 'state.json') | ConvertFrom-Json
if ($state.phase -ne 'running') { throw 'The supervised renderer must be running.' }
$capture = Join-Path $state.attempt 'cpu.opt'
python Tools/Profiling/Optick/optick_capture.py --attempt $state.attempt --output $capture --start-after 100 --frames 32
if ($LASTEXITCODE -ne 0) { throw 'Capture failed.' }
python Tools/Profiling/Optick/optick_summary.py $capture
```

Check the supervisor result before using the [summary](../../../Tools/Profiling/Optick/optick_summary.py). Use CPU-only Optick captures and measure overhead against an uncaptured baseline.

## Mid-frame allocations

Use a Windows Debug diagnostic. Run `Report` first, then set `$mode` to `'Gate'` to enforce the budget after addressing any problems.

```powershell
$mode = 'Report'
$alloc = $run.Clone()
$alloc.OutputRoot = $run.OutputRoot + '-alloc-' + $mode
.\Tools\Smoke\FrameworkSmokeTest.ps1 @alloc -DiagnosticPresents 120 -MidFrameAllocations $mode
```

Keep Optick, performance mode, camera scripts and capture options out of gate runs. Check [runner constraints](../../../Tools/Smoke/FrameworkSmokeTest.ps1) if changing the window.

1. Compare `MID_FRAME_ALLOC` in `events.log` with `result.txt`. Separate rendering success from allocation results.
2. For `mid_frame_alloc_coverage` check `failure_reason`, observer support, measured presents and worker participation. Restore coverage before interpreting totals.
3. For `mid_frame_alloc_budget` locate the first offending present and narrow by phase and allocation origin. Fix the owner, then repeat under the same window. Never add a blanket exemption. See [allocation tracking](../../../Source/Core/Memory/AllocationTracker.cpp) and [budgets](../../../Source/EngineConfig.h).
