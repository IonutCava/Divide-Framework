# 0006 · Luau scripting runtime

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

ChaiScript allocated even for small fixed-step calls. Pooling would still leave that work in the interpreter. Luau offered sandboxing, native vectors and allocation-free steady-state calls.

## Decision

Isolate each [Script](../../Source/Scripting/Script.cpp) in its own sandbox. Expose only explicitly registered capabilities. Track VM allocations and keep steady-state calls and bindings allocation-free. Use a VM from one thread at a time. From the first evaluation attempt, even a failed one, use and destroy file-backed scripts only on the main thread. Reload outside scene updates. A callback for a finished or failed reload must leave its own script alive.

Treat project configuration as trusted code policy. A data-driven scene may run its own fixed-step script only when the project names that scene explicitly. [ScenePool](../../Source/Scenes/ScenePool.cpp) gives registered C++ factories precedence. Imported assets and scene files cannot select a script path or grant permission to run code.

## Consequences

Prefer a script per system when VM cost matters. Contain script errors, keep the last good body on failed reload and resolve handles again on successful reload. Notify owners of the two outcomes separately. Bindings must outlive their scripts and leave engine state consistent on failure. See [binding tests](../../Source/UnitTests/Test-Engine/ScriptingTests.cpp).
