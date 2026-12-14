# 0006 · Luau scripting runtime

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

ChaiScript allocated even for small fixed-step calls. Pooling would still leave that work in the interpreter. Luau offered sandboxing, native vectors and allocation-free steady-state calls.

## Decision

Isolate each [Script](../../Source/Scripting/Script.cpp) in its own sandbox. Expose only explicitly registered capabilities. Track VM allocations and keep steady-state calls and bindings allocation-free. Use a VM from one thread at a time. From the first evaluation attempt, even a failed one, use and destroy file-backed scripts only on the main thread. Reload outside scene updates. A reload callback must leave its own script alive.

## Consequences

Prefer a script per system when VM cost matters. Contain script errors, keep the last good body on failed reload and resolve handles again on successful reload. Bindings must outlive their scripts and leave engine state consistent on failure. See [binding tests](../../Source/UnitTests/Test-Engine/ScriptingTests.cpp).
