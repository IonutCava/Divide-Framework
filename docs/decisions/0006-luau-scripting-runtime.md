# 0006: Luau scripting runtime

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

The engine embedded ChaiScript (vendored under `Source/ThirdParty/ChaiScript`).
ChaiScript boxes every temporary value on the heap. A minimal call from C++
into a script function costs about 16 heap allocations, and the LightEngine
animation script cost about 20,000 allocations and 2 ms per fixed step in
Release. That breaks the mid-frame allocation gate
([Memory and allocation tracking](../architecture/memory.md)) and the frame
budget. No binding or arena choice removes the floor, because the
interpreter allocates internally.

An out-of-tree benchmark ran the same 100-light animation on ChaiScript,
Lua 5.5, LuaJIT, Luau, AngelScript and Wren. Luau ran it with zero allocations
per step at about 21 µs per step in Release. It is sandboxable, ships through
vcpkg, and has a native 3-component `vector` value type.

## Decision

Status: implemented by `Source/Scripting/Script.cpp`.

- **Runtime.** Scripts are [Luau](https://luau.org) (vcpkg port `luau`, CMake
  package `unofficial-luau`, targets `unofficial::luau::Luau.VM` and
  `unofficial::luau::Luau.Compiler`). Script files use the `.luau` extension.
  ChaiScript is removed.
- **One VM per `Script`.** Each `Script` owns one `lua_State`. States are
  isolated from each other; a script reaches engine state only through
  functions its owner registers.
- **Allocator.** Every VM allocation goes through `Script`'s `lua_Alloc`,
  which forwards to mimalloc when `ENABLE_MIMALLOC` is defined and to the C
  heap otherwise. Each request runs inside
  `Memory::ScopedHeapSeam(AllocationOrigin::SCRIPT_VM, bytes)`, so script heap
  growth during a tracked frame counts as a disallowed mid-frame allocation and
  fails a `Gate` smoke run. The smoke record reports it as
  `origin_script_vm`. `Script::memoryBytes()` reports the VM's live bytes and
  `Script::allocationCount()` counts its allocations.
- **Sandbox.** Luau's standard libraries are opened with `luaL_openlibs`; none
  of them reach files, processes or the network. `print` is routed to
  `Console`. The first `eval` calls `luaL_sandbox`, which makes the built-ins
  and every engine global and function read-only. The script body runs on a
  sandboxed thread (`luaL_sandboxthread`), so the script can still create its
  own globals. There is no `require`.
- **Errors never escape.** Script code runs only through `lua_pcall`. A compile
  error, a load error or a runtime error is logged through `Console::errorfn`
  with the script name and message, and the call reports failure to its caller.
  Each distinct message is logged once until the script body runs again or a
  reload is attempted, up to
  `Config::Scripting::MAX_LOGGED_ERRORS` messages. C++ exceptions never cross
  the `Script` API: the binder turns exceptions that are not `std::exception`
  into Luau errors, and Luau's protected call catches the rest. A registered
  C++ function reports a bad argument through `luaL_error`, which raises a Luau
  error and unwinds back to the `lua_pcall` in `Script`.
- **Function handles.** `Script::findFunction(name)` resolves a global script
  function, caches the result (found or not) by name until the body runs
  again, and returns a `Script::FunctionHandle` that carries the issuing
  script's GUID and body generation, so it calls nothing in another script or
  in a later body. Reassigning the global later does not change a cached
  handle. A body cannot run again while a call or body of the same script is
  on the stack; the attempt is reported as an error.
  `Script::call(handle, args...)` pushes numbers, booleans and `vec3<F32>`
  (as a Luau `vector`) and calls the function. This path allocates nothing; a
  script body that also allocates nothing (no new tables, strings or closures
  per call) runs allocation-free per step.
- **Bindings.** `Script::registerFunction(name, callable)` binds a C++ callable.
  Arguments and returns may be integral types, `F32`, `D64`, `bool`,
  `vec3<F32>` and, for arguments only, `std::string_view`. Arguments are
  type-checked without Luau's string and number coercion. An integer above
  2^53 in magnitude has no exact Luau number, so `setGlobal`, `call` and bound
  function returns reject it instead of rounding it. A function may return one value or
  nothing. The callable is copied into Luau userdata when it is registered;
  calling it allocates nothing.
- **Threading.** A `Script` is used by one thread at a time. A file-backed
  `Script` joins the hot-reload registry on its first `eval`, even a failed one;
  from then on it is used only on the main thread. The registry is guarded by a
  mutex taken briefly on that first `eval`, on destruction and while hot reload
  picks the scripts to reload, never on the call path or while a script runs.
- **Hot reload.** Non-shipping builds watch the directory of every file-backed
  `Script`. The watcher callback only queues the changed file's full path. `Script::idle()`, which
  `Kernel::idle` calls outside the scene update, drains the queue, recompiles
  every `Script` loaded from that file and runs the new body on a fresh
  sandboxed thread. A script whose new version fails to compile or whose new
  body fails keeps running its previous version. Handles from `findFunction` become stale on reload: owners register
  a reload callback with `Script::onReload` and resolve their handles again
  there. A script directory that does not exist yet is checked again every
  `Config::Scripting::WATCH_RETRY_INTERVAL_MS`. When any directory's watch
  starts, its scripts whose file was written since they last read it are
  reloaded. A directory that exists but cannot be watched is
  logged and not retried, because a failed watch can leak descriptors.

## Budgets

- **Per step.** The function-handle call path and the bindings allocate
  nothing. A script that allocates per call is a script bug the allocation gate
  reports. Reference cost: 100 lights animated by one call per fixed step took
  about 21 µs in Release on the benchmark machine.
- **Memory.** A VM with the standard libraries takes about 270 KB once
  created and about 330 KB after a trivial body runs (Debug, x64);
  `Config::Scripting::EMPTY_VM_MEMORY_BUDGET_BYTES` caps it and a unit test
  enforces the cap. `Script::memoryBytes()` reports the exact figure. Owners
  with many scripts should share one `Script` per system rather than create one
  per entity.

## Rejected alternatives

- *Keep ChaiScript and pool its allocations:* the allocation floor is inside the
  interpreter; arenas would only move the churn, not remove it.
- *LuaJIT:* fast, but stuck on Lua 5.1 semantics, with no arm64 macOS JIT
  guarantees and no sandbox.
- *Lua 5.5:* allocation-free, but slower than Luau and without a built-in
  sandbox or vector type.
- *AngelScript and Wren:* AngelScript allocated per call in the benchmark
  scripts; Wren is slower and harder to sandbox.

## Consequences

- The scripting tests in `Source/UnitTests/Test-Engine/ScriptingTests.cpp` use
  Luau.
- Bound engine functions must leave no partially changed engine state behind
  when they raise a Luau error, because the error unwinds out of them.
- `require` and shared script modules are planned, not implemented.
