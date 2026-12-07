# Scripting

<!-- Copyright (c) 2026 DIVIDE-Studio -->

The runtime contract, its budgets and the reasons for choosing Luau are in
[decision 0004](../decisions/0004-luau-scripting-runtime.md). This guide covers
how to use it.

## Scope and ownership

- `Source/Scripting/Script.cpp` and `Headers/Script.h`/`Script.inl`: one
  sandboxed Luau VM per `Script`, the typed binder, the function-handle call
  path and hot reload.
- `Source/Scripting/GameScript.cpp`: a `Script` that is also a
  `FrameListener`. Its frame hooks do nothing yet.
- `Source/Core/Kernel.cpp`: calls `Script::OnStartup`, `Script::idle` (every
  frame, outside the scene update) and `Script::OnShutdown`.
- `Source/UnitTests/Test-Engine/ScriptingTests.cpp`: evaluation, bindings,
  handles, sandbox, error, allocation and hot-reload tests.

## Using a script

1. Construct the `Script` from a `.luau` file path or from source code. The
   source is compiled immediately; a compile error is logged.
2. Add engine values with `setGlobal` and engine functions with
   `registerFunction`. Both must happen before the first `eval`.
3. Call `eval` (or `eval(result)` to read a returned value) to run the body.
   The body defines the script's functions and may call bound functions.
4. Resolve the functions you call often with `findFunction`, once, and call
   them with `call(handle, args...)`.
5. Register an `onReload` callback that resolves the handles again. Handles
   from an older version fail to call after a reload.

```cpp
Script script( "lightAnimation.luau" );
script.registerFunction( "setPosition", [&]( const I32 index, const vec3<F32> position ) { ... } );
script.eval();
Script::FunctionHandle update = script.findFunction( "update" );
script.onReload( [&update]( Script& s ) { update = s.findFunction( "update" ); } );
// Every fixed step:
script.call( update, deltaSeconds );
```

## Value mapping

| C++ | Luau |
|---|---|
| `bool` | `boolean` |
| Floating-point types | `number` |
| Integral types | `number`; a fraction or an out-of-range value raises a Luau error |
| `vec3<F32>` | `vector` (`vector.create(x, y, z)`) |
| `std::string_view` | `string`, arguments only; the view is valid only during the call |

Bound functions return one of these values or nothing. `setGlobal`, `call`
arguments and `eval` results take the same types except strings.

## Writing allocation-free scripts

A call costs no heap allocation when its arguments are numbers, booleans or
vectors and the script function creates no tables, strings or closures. Build
tables when the body runs, keep state in upvalues or those tables, and pass
vectors by value. `Script::allocationCount()` and `Script::memoryBytes()` show
whether a call allocated; a script that allocates during a tracked frame shows
up as `origin_script_vm` in the smoke allocation record and fails a `Gate` run.

## Errors

Nothing a script does can throw into the engine. Compile errors, runtime
errors and bad arguments to bound functions are logged with the script name
and the failing call returns `false`. Each distinct message is logged once
until the script reloads, so a script that fails every step does not flood the
log. A bound function that detects bad input should raise a Luau error with
`luaL_error` before it changes engine state.

## Sandbox

Scripts get Luau's standard libraries, which have no file, process or network
access, and a `print` that writes to the console. After the first `eval`, the
built-in libraries and everything added with `setGlobal` or
`registerFunction` are read-only. A script may still create its own globals.

## Hot reload

Non-shipping builds watch the directory of every `Script` loaded from a file.
When the file changes, the next `Script::idle` recompiles it and runs the new
body on a new thread. If the new version fails to compile or its body fails,
the old version keeps running. Reload callbacks run on the main thread while
the script registry is locked; they must not create or destroy a `Script`.
After the first `eval`, use a file-backed `Script` only from the main thread,
because hot reload runs there.

## Known limitations

- There is no `require`; each script is one file.
- Script state is lost on reload. Keep anything that must survive a reload in
  the engine and pass it back in.
