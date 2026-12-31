# Working on Divide-Framework

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Divide is a 3D-first C++23 game engine and editor. Keep engine systems genre-agnostic and leave room for 2D. **Source, tests and build configuration are the authority on current behaviour.** Follow the [component map](Docs/Architecture/index.md) to the code. Check the [glossary](Docs/Glossary.md) for local terms and [decisions](Docs/Decisions/README.md) for design intent.

## Documentation

- Give each term one short definition and each subsystem one route to its source. Link to definitions and tests. Leave algorithms, call sequences, defaults, API inventories and implementation status to the code.
- Record durable architectural choices and trade-offs before implementing them. Mark future intent explicitly. Keep the decision and the change it governs together. Put feature plans, measurements and handoffs in the task or issue.
- Update docs only when terminology, locations, decisions, rules or reusable procedures change. Keep the [README](README.md) for people building and running Divide. Preserve licences and [dependency provenance](Docs/Dependencies.md).
- Keep shared engineering policies here, code conventions in the coding standards and repeatable tasks in `.github/skills/`. Keep the [agent](.agents/skills/divide-framework/SKILL.md) and [Claude](.claude/skills/divide-framework/SKILL.md) skill entry points limited to routing. Keep tool-specific instructions limited to their own scope.

## Agent skills

### Issue tracker

See [issue tracking](Docs/Agents/issue-tracker.md) and the [issue procedure](.github/skills/divide-issues/SKILL.md).

### Triage labels

Use the [triage label mapping](Docs/Agents/triage-labels.md).

### Domain docs

Follow the [domain guide](Docs/Agents/domain.md) and the [checkout layout](Docs/Decisions/0037-checkout-layout.md).
Keep these links here when updating agent integrations.

## Task guides

Read the matching guide before starting a task below, even if your agent's skill list omits it.

| When you need to… | Read |
|---|---|
| Configure, build or select Catch2 tests | [Build and test](.github/skills/divide-build-test/SKILL.md) |
| Validate a scene, check a PR or investigate a failed run | [Smoke testing and recovery](.github/skills/divide-smoke/SKILL.md) |
| Compare images, script a camera or inspect a draw | [Visual diagnosis](.github/skills/divide-visual-debug/SKILL.md) |
| Measure frame time or investigate allocations | [Profiling and allocations](.github/skills/divide-profile/SKILL.md) |
| Read, triage or manage Divide issues | [GitHub issues](.github/skills/divide-issues/SKILL.md) |

## Engineering rules

- **Before writing, modifying or reviewing code**, read the [coding standards](Docs/CodingStandards.md). Authors and independent reviewers must apply the [review checks](Docs/CodingStandards.md#review-checks), including subsystem separation.
- Prioritise frame time. Target 16.66 ms or less. Stay interactive on slow CPUs and Vulkan 1.4 hardware, scale work to faster devices and conserve RAM and VRAM at every tier.
- Prefer contiguous data, batching and parallel work where they help. Avoid per-frame allocations. Justify allocation exemptions with an owner and a reason. Never retain frame scratch in persistent state. See [arena lifetime](Docs/Decisions/0003-frame-arena-lifetime.md).
- Prefer engine pools and per-worker output, atomics or concurrent queues. Keep locks brief and off frame paths. Never hold one across a task wait. Keep task inputs alive until completion. Avoid `std::execution` on frame paths because it can allocate.
- Queue resource loads, unloads, validation and scene graph changes for frame start or end. Never validate or mutate graph structure during scene updates or destroy nodes in event callbacks. Preserve world transforms when reparenting under a valid transform.
- Use [FileManagement](Source/Platform/File/Headers/FileManagement.h) for **all** file system access, including tools and tests. Outside `Source/Platform/File/` restrict `std::filesystem` to path values and manipulation. Add missing wrappers there with error returns and [tests](Source/UnitTests/Test-Platform/FileManagement.cpp).
- Prefer standard types and engine aliases. Choose EASTL for a [specific benefit](Docs/Decisions/0005-eastl-versus-std.md). Preserve ordering, lifetime and thread safety. Use engine numeric aliases, `size_t` for sizes and indices, and [checked conversion helpers](Source/Platform/Headers/PlatformDataTypes.h).
- Group constants in [EngineConfig.h](Source/EngineConfig.h) under the subsystem's `Config` namespace. Keep runtime configuration data-only. Use narrowly scoped `class` helpers in `Attorney` for privileged access.
- Support Windows, Linux and macOS on x64 and arm64. Guard platform APIs and provide portable alternatives. Preserve OpenGL and Vulkan parity. Reuse `APP_LIB_DIVIDE`, `APP_EXE_DIVIDE`, `APP_EXE_PROJECT_MANAGER` and the shared compiler flag lists.
- Use LF line endings in every text file except `.bat` and `.cmd`; [.gitattributes](.gitattributes) enforces this. End files with a newline.
- Reserve `DIVIDE_ASSERT` for programming errors. Use fatal unexpected-call macros only for unrecoverable paths. For broken content, log once, show an obvious placeholder and keep running. Remove temporary validation.
- Require compatible licensing and attribution for external code and assets.
- When a task needs an asset (model, texture, sound, music, animation, font), search for a free, human-made one with a compatible licence first. Generate one only when the search finds nothing suitable. Procedural content is exempt: geometry primitives, noise for images or sound, LUTs and similar patterns.

## Subsystem boundaries

- Keep feature policy in the subsystem that owns it. Pass generic capabilities down to shared code. For example, vegetation selects its shader bindings and materials apply them without recognising feature names or asset paths.
- Register new C++ scenes through [ScenePool](Source/Scenes/ScenePool.cpp). Keep loading scenes private until ready. Update readers and writers together and preserve imported hierarchy overrides.
- Use owned snapshots for background navigation builds. Never mutate tiles in active use. Keep long bakes and texture encodes out of frame-thread task waits.
- Keep Jolt types inside [the backend](Source/Physics/Jolt/). Nodes describe their shapes through [CollisionGeometry](Source/Physics/Headers/CollisionGeometry.h) or [ManualCollider](Source/Physics/Headers/ManualCollider.h), so the backend never checks a node's type. Preserve scale on pose write-back. Keep terrain and instanced vegetation static and avoid a body per tree.
- Name descriptor slots by their [slot enums](Source/Platform/Video/Headers/DescriptorSetsFwd.h), never by number, in registration, bindings and shaders. A new fixed slot needs a named entry.
- Check actual GPU completion before reusing buffers. A mapped pointer or elapsed frame count is insufficient. Check [recording and submission dependencies](Docs/Decisions/0018-render-ordering.md) separately.
- Distinguish window units from drawable pixels. Keep docking IDs stable and remove undo entries before their owners die. Respect [input ownership](Docs/Decisions/0017-input-ownership.md).
- Use bounded loopback tests for networking. Keep context shutdown and joins outside the context's own callbacks.

## Features and games

- Start game policy in its project. Promote shared code to `Source/` when a second scene or game needs it. Start with clearly marked greybox assets. Keep tuning in editable, reloadable scene data or scripts where practical.
- Advance gameplay only on the [fixed simulation tick](Source/Core/Headers/LoopTimingData.h). Rendering reads simulation state. Keep simulation headless, seed randomness with [RandomStream or RandomBits](Source/Core/Math/Headers/SeededRandom.h), route input through the game thread and support recording and replay. Use fixed time and offline audio for deterministic runs.
- Follow the [world conventions](Docs/Decisions/0001-world-conventions.md). State frame-time and memory budgets per relevant hardware tier in the task. Expose counters for smoke runs, debug visualisation and an editor view where useful. Measure against those budgets.

## Build and validation

- Build the smallest affected target with matching presets. Start with focused checks and expand as needed. Require warning-free builds except for vendored code. Treat all GPU validation messages, including OpenGL debug and performance warnings, as failures.
- Specify core engine behaviour with Catch2. Cover maths, construction and lifetime, OS wrappers, serialisation round trips and cache versions, threading, resource handles, graph and ECS changes, general GUI operations, command buffers, pipelines, reflection and fixed stepping. For enumerable surfaces such as script bindings, add guards naming missing cases. Trivial utilities can skip these guards.
- Test engine policy without mirroring the implementation. Skip trivial accessors, defaults, tuning, third-party behaviour, CI and build scripts. Keep timing tests for critical primitives such as task pools and arenas only. Do not add external test harnesses.
- Keep gameplay and replay tests in their owning project. Use smoke runs and captures for content, device or window behaviour, visuals, editor workflows, individual controls and debug tools. Inspect scene dynamics before judging results. Freeze or mask variation and state the comparison tolerance.
- Give large features a dedicated validation scene with representative actors. Extend the smoke harness as needed. For runtime failures inspect `Output/Logs/errors.log` and `Output/Logs/console.log` before assigning a cause.
- **Before opening any PR**, pass a [quick smoke](.github/skills/divide-smoke/SKILL.md) on the affected scene, falling back to `Games / WarScene`. Changes that no build, test or engine run reads, such as documentation and notice or licence text, open without a local build, tests or smoke. Use full acceptance (at least 300 presents) when required for merge. Windows-specific changes and supervisor or recovery changes require Windows validation before merge.

## Collaboration

- Clarify ambiguous requirements. If the user is unavailable, follow established practice and state the assumption. Interpret `origin/main` in outside instructions as the repository default, currently `origin/master`.
- Submit new reusable utilities in their own PR. Stack the feature branch and PR on it, then retarget after the utility merges.
- Have a separate agent with fresh context review every change. Use harness review automation when available. Never approve your own work. Require real paths and symbols. Reviewers may discard findings without a concrete failure scenario.
- Report checks run, results and gaps. Local results cover only the environments tested.
