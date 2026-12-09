# Scripting

<!-- Copyright (c) 2026 DIVIDE-Studio -->

The runtime contract, its budgets and the reasons for choosing Luau are in
[decision 0006](../decisions/0006-luau-scripting-runtime.md). This guide covers
how to use it.

## Scope and ownership

- `Source/Scripting/Script.cpp` and `Headers/Script.h`/`Script.inl`: one
  sandboxed Luau VM per `Script`, the typed binder, the function-handle call
  path and hot reload.
- `Source/Scripting/SceneScriptBindings.cpp`: generic scene-node calls for
  scripts. The owning scene or system creates one per scene graph and
  registers it with its scripts.
- `Source/Scripting/GameScript.cpp`: a `Script` that is also a
  `FrameListener`. Its frame hooks do nothing yet.
- `Source/Core/Kernel.cpp`: calls `Script::OnStartup`, `Script::idle` (every
  frame, outside the scene update) and `Script::OnShutdown`.
- `Source/UnitTests/Test-Engine/ScriptingTests.cpp`: evaluation, bindings,
  handles, sandbox, error, allocation, hot-reload and scene-binding tests.

## Using a script

1. Construct the `Script` from a file path ending in `.luau` (in any letter
   case; a bare file name is relative to the working directory) or from
   source code. The source is compiled immediately; a compile error is logged.
2. Add engine values with `setGlobal` and engine functions with
   `registerFunction`. Both must happen before the first `eval`.
3. Call `eval` (or `eval(result)` to read a returned value) to run the body.
   The body defines the script's functions and may call bound functions.
4. Resolve the functions you call often with `findFunction` and call them
   with `call(handle, args...)`. The first lookup of a name allocates; later
   lookups of the same name, found or not, return the cached result without
   allocating. The cache holds the function the name referred to at the first
   lookup and lasts until the body runs again, so a script that later assigns
   a different function to that global is not seen through the handle.
5. Register an `onReload` callback that resolves the handles again. Handles
   from an older version fail to call after a reload, and a handle only calls
   into the script that issued it.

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
| `F32`, `D64` | `number`; a finite value outside the target's range raises a Luau error |
| Integral types | `number`; a fraction or an out-of-range value raises a Luau error. An integer above 2^53 in magnitude has no exact script number: `setGlobal` and `call` reject it with an error, and a bound function that returns one raises a Luau error |
| `vec3<F32>` | `vector` (`vector.create(x, y, z)`) |
| `std::string_view` | `string`, arguments only; the view is valid only during the call |

Arguments are not coerced: a bound function that takes a number rejects a
numeric string such as `"7"`, and one that takes a string rejects a number.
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
errors, bad arguments to bound functions and exceptions of any type thrown by
bound functions are logged with the script name, and the failing call returns
`false`. Each distinct message is logged once until the script body runs again
or a reload is attempted, so a script that fails every step does not flood the
log. After `Config::Scripting::MAX_LOGGED_ERRORS` distinct messages, new ones
are counted but not logged. `Script::errorCount()` counts every error and
`Script::loggedErrorCount()` the distinct messages logged. A bound function
that detects bad input should raise a Luau error with `luaL_error` before it
changes engine state. A script's body cannot run again while one of its own
calls or bodies is running, so a bound function that calls `eval` on the
script calling it gets `false` and an error, and the running call finishes
normally.

## Sandbox

Scripts get Luau's standard libraries, which have no file, process or network
access, and a `print` that writes to the console. After the first `eval`, the
built-in libraries and everything added with `setGlobal` or
`registerFunction` are read-only. A script may still create its own globals.

## Hot reload

Non-shipping builds watch the directory of every `Script` loaded from a file.
When the file changes, the next `Script::idle` recompiles every `Script`
loaded from that exact file and runs the new body on a new thread. If the new
version fails to compile or its body fails, the old version keeps running.
A script is watched from its first `eval`, even if that eval fails, so fixing
a script that never loaded reloads it and runs its reload callbacks. A script
directory that does not exist yet is checked again every
`Config::Scripting::WATCH_RETRY_INTERVAL_MS`. When a directory's watch starts,
every registered script in it whose file was written since the script last
read it is reloaded, because files written before the watch started raised no
change event. Write times are compared at microsecond precision
(`pathLastWriteTimeMicroseconds`), so two writes within one second count as a
change. A directory that exists but cannot be watched is logged and not
retried.
Reload callbacks run on the main thread without the script registry locked,
so they may create, evaluate or destroy other scripts, but not the script
being reloaded. A callback may register more callbacks on the same script;
those run from the next reload. After the first `eval`, use and destroy a file-backed `Script` only
on the main thread, because hot reload runs there.

## Scene-node calls

Scripts address every scene node the same way, so the call that moves a light
also moves a box:

| Call | Effect |
|---|---|
| `findNode(name)` | Returns a handle for the scene node with that name, or −1 and logs an error |
| `getPosition(handle)` | `vector`, local space, including a position set earlier in the same frame |
| `setPosition(handle, position)` | `vector`, local position in metres |
| `setRotation(handle, yaw, pitch, roll)` | Local rotation in degrees |
| `setScale(handle, scale)` | `vector`, local scale; a scale with unequal components switches the node to non-uniform scaling |
| `setLightColour(handle, colour)` | `vector` (r, g, b), each channel in [0, 1], colour of the node's point, spot or directional light; for a live light, a channel outside that range or not finite raises a Luau error |
| `setLightIntensity(handle, value)` | Intensity of the node's light |
| `setLightRange(handle, metres)` | Range of the node's light |

Rules:

- `findNode` searches the scene graph and allocates. Resolve handles once,
  when the script body runs, and reuse them every tick; the other calls are
  constant time and allocate nothing.
- Run scripts that resolve nodes after the scene has loaded, for example from
  `Scene::postLoadMainThread()`, so nodes loaded from XML exist.
- A handle becomes invalid when its node is destroyed, and light calls stop
  once the node loses its light. `SceneGraph::structureRevision()` changes
  whenever a node is destroyed or gains or loses a component. Each handle
  remembers the revision it was resolved at; a call compares it and, only when
  it changed, re-resolves that one handle with the constant-time
  `SceneGraph::findNodeByGUID()`.
- An invalid handle, or a light call on a node without a light, does nothing.
- `SceneScriptBindings` must outlive every script it is registered with.
- Bindings created without a scene graph find nothing; every call is inert.
- Calls that change state run on the thread that calls into the script. Drive
  scripts that change scene state from the fixed simulation step.

Add calls that work on any node, or on any node with a given component,
rather than calls tied to one scene or feature. Keep per-call work constant
time by caching what the call needs when `findNode` resolves the handle. Add
each new call to `SceneScriptBindings::CallNames()`; the `[scripting]` unit
tests fail when `registerWith` registers a call the list does not name, or the
list names a call that is not registered. Document new calls in the table
above and in `Source/Scripting/Headers/SceneScriptBindings.h`.

## Known limitations

- There is no `require`; each script is one file.
- Script state is lost on reload. Keep anything that must survive a reload in
  the engine and pass it back in.
- Handles of destroyed nodes are cleared, not reused, so a script that keeps
  resolving short-lived nodes grows the handle table until the bindings are
  recreated.
- The unit tests exercise the scene-node calls without a scene graph, because
  a `Scene` needs a GPU device and GUI to construct. Calls against real nodes
  are checked by the LightEngine smoke-run self-check (see
  [LightEngine test scene](rendering.md#lightengine-test-scene)).
