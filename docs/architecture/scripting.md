# Scripting

## Scope and ownership

- `Source/Scripting/Script.cpp` and `Headers/Script.h`/`Script.inl`: one
  ChaiScript context per `Script`. `addGlobal` adds a value to the global
  scope, so functions the script defines can read it when C++ calls them
  later. `registerFunction` exposes a C++ callable, `eval` runs the script
  source, and `evalCode` evaluates extra code, for example to fetch a script
  function as a `std::function`.
- `Source/Scripting/ScriptBindings.cpp`: modules every script gets, including
  the math helpers (`sin`, `cos`, `floor`, `fmod`, ...) and the `f64vector`
  type.
- `Source/Scripting/SceneScriptBindings.cpp`: generic scene-node calls for
  scripts. The owning scene or system creates one per scene graph and
  registers it with its scripts.
- `Source/UnitTests/Test-Engine/ScriptingTests.cpp`: script, binding and
  global-scope tests.

## Scene-node calls

Scripts address every scene node the same way, so the call that moves a light
also moves a box:

| Call | Effect |
|---|---|
| `findNode(name)` | Returns a handle for the scene node with that name, or −1 and logs an error |
| `getPosition(handle)` | `f64vector` `[x, y, z]`, local space, including a position set earlier in the same frame |
| `setPosition(handle, x, y, z)` | Local position in metres |
| `setRotation(handle, yaw, pitch, roll)` | Local rotation in degrees |
| `setScale(handle, x, y, z)` | Local scale |
| `setLightColour(handle, r, g, b)` | Colour of the node's point, spot or directional light |
| `setLightIntensity(handle, value)` | Intensity of the node's light |
| `setLightRange(handle, metres)` | Range of the node's light |

Rules:

- `findNode` searches the scene graph. Resolve handles once, when the script
  is evaluated, and reuse them every tick; the other calls are constant time.
- Evaluate scripts that resolve nodes after the scene has loaded, for example
  from `Scene::postLoadMainThread()`, so nodes loaded from XML exist.
- A handle becomes invalid when its node is destroyed. `SceneGraph` bumps
  `nodeRemovalRevision()` on every node destruction; the bindings compare it
  once per call and only search the graph again when it changed.
- An invalid handle, or a light call on a node without a light, does nothing.
- `SceneScriptBindings` must outlive every script it is registered with.
  Release the script, and any `std::function` fetched from it, first.
- Bindings created without a scene graph find nothing; every call is inert.
- Calls that change state run on the thread that calls into the script. Drive
  scripts that change scene state from the game thread.

## Error handling

`eval` and `evalCode` catch ChaiScript errors and log them. A `std::function`
fetched from a script calls ChaiScript directly, so the caller must catch
`chaiscript::exception::eval_error` and `std::exception` itself, log once, and
stop calling the function (see `LightEngine::postLoadMainThread()`). Broken
script content must never stop the engine.

## Adding calls

Add calls that work on any node, or on any node with a given component,
rather than calls tied to one scene or feature. Keep per-call work constant
time by caching what the call needs when `findNode` resolves the handle.
Add each new call to `SceneScriptBindings::CallNames()`; the
`[scripting]` unit tests check that every listed name resolves in a script.
Document new calls in the table above and in
`Source/Scripting/Headers/SceneScriptBindings.h`.

## Known limitations

- `Script`'s file watcher only covers `assets/scripts/`, so scripts in project
  scene folders are not hot-reloaded.
- Handles of destroyed nodes are cleared, not reused, so a script that keeps
  resolving short-lived nodes grows the handle table until the bindings are
  recreated.
