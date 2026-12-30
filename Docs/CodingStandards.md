# Divide coding standards

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Apply these conventions to first-party engine, editor, tool, test, game, shader and script code. Follow [engineering rules](../AGENTS.md#engineering-rules) for engine policy.

- Format new code and the related code a change touches, including the surrounding alignment group. Leave unrelated code and filenames alone unless explicitly asked to restyle them.
- Follow the upstream project's local conventions in third-party code. Preserve licences and attribution. Change generated code through its generator and respect its output conventions.
- Keep exceptions local. Explain non-obvious constraints from language syntax, external APIs, compatibility or measured performance. Inconsistent legacy style alone does not justify a deviation.

## Review checks

Before handoff, the author checks the diff. The independent reviewer repeats these checks and reports violations in new or modified code with the path and symbol.

1. **Check subsystem separation.** Use the [component map](Architecture/index.md) and [subsystem boundaries](../AGENTS.md#subsystem-boundaries) to identify who owns each decision. Trace it from caller to shared implementation. Would adding another feature require editing shared code to recognise a feature name, asset path or concrete caller? If so, move the choice back to its owner and pass the selected data or capability across the boundary.
2. Look for existing utilities before adding helpers. Reuse or extend suitable facilities. Check ownership through teardown, callback storage, failure paths and any new work or allocation on a frame path.
3. Check the changed groups against the examples below, including argument counts, labels and alignment. Verify that interface names, bindings and generated contracts still match their consumers.

## Layout

Use four spaces per level and spaces for alignment. Aim for 120 columns in a normal editor. Wrap for readability, allowing longer lines when a break would obscure the code.

Use one space inside nonempty parentheses, including grouped expressions. Keep `()` empty. Put a space before the opening parenthesis of a control statement. Attach it directly to a function name.

```cpp
for ( NavMeshMap::value_type& it : _navMeshes )
{
    it.second->debugDraw( state );
}
```

Always brace control bodies, including early returns. Put opening block braces on their own lines for namespaces, types, functions, accessors, lambdas and control flow. Start `else`, `else if`, `catch` and the trailing `while` of a `do` loop on new lines. Keep compact value initialisers inline. Put multiline initialiser braces on separate lines.

### Alignment

Align operators in consecutive related statements. Align names as well in related declarations. Apply the same grouping to compound assignments and enum values. A blank line ends a group. Avoid padding unrelated statements.

```cpp
_activeRebuild._radius    = request._radius;
_activeRebuild._root      = request._root;
_activeRebuild._bounds    = request._bounds;
_activeRebuild._snapshot  = request._snapshot;
_activeRebuild._callbacks = MOV( request._callbacks );

const F32 speed        = 10.f;
const F32 acceleration = 2.f;
const U32 iterations   = 5u;
```

### Parameters and arguments

Keep short signatures inline. When a declaration or definition is too long, put one parameter per line, with the first after `( ` and the rest directly beneath it. Keep the closing parenthesis after the last parameter. Parameter names already label a signature.

```cpp
void AIManager::runRegionRebuild( const AIEntity::PresetAgentRadius radius,
                                  const SceneGraphNode* root,
                                  const BoundingBox& bounds,
                                  const std::shared_ptr<Navigation::NavigationMeshLoader::NavSceneSnapshot>& snapshot )
{
    // ...
}
```

Count the arguments actually supplied to each function or constructor call.

| Arguments | Call layout |
| --- | --- |
| 1–3 | Keep inline where practical. Break long expressions for clarity when needed. |
| 4–5 | Keep inline if the call fits. Otherwise stack every argument under the first. |
| 6 or more | Always stack. Label every argument with the declared parameter name, including obvious ones. Align the comment markers. |

This [renderer test](../Source/UnitTests/Test-Engine/RendererTests.cpp) call uses the names from [observeDraw](../Source/Platform/Video/Headers/DrawBatchingMetrics.h).

```cpp
metrics.observeDraw( fixture.list(),             //commands
                     1u,                         //drawIndex
                     *fixture.commandsByDraw[0], //draw
                     consumed,                   //consumed
                     batch._drawCount,           //batchDrawCount
                     stop );                     //stop
```

## C++ names

Choose descriptive names. Preserve overrides, external contracts and existing engine aliases. Avoid Hungarian notation and type prefixes.

| Kind | Convention and examples |
| --- | --- |
| Types, aliases, namespaces | PascalCase, e.g. `NavigationMesh`, `NavMeshMap`, `Navigation`. Keep established aliases such as `float3` and lowercase standard-library replacements such as `vector`, `map` and `string`. |
| Free and static functions | PascalCase, e.g. `ComputeViewports()`, `GetMouseState()` |
| Instance methods, local lambdas, parameters, locals | camelCase, e.g. `updateScene()`, `isValid`, `deltaTimeUS` |
| Class and struct data members at any access level | `_frameCount`, `_isRunning` |
| Static members and function-local statics | `s_frameCount` |
| File and namespace globals | `g_frameCount` |
| Named `constexpr` values at any scope | `MAX_FRAME_COUNT` takes precedence over prefixes. Runtime `const` follows the normal scope rules. |
| Template parameters | Prefer `typename ResourceType`. Use `T`, `N`, `K` or `V` for obvious generic roles. |

- Preserve familiar acronyms as in `GFXDevice`, `newGPUBuffer()` and `_nodeID`. Lowercase an initial acronym in camelCase, as in `gpuTime`.
- Name booleans positively with a verb wherever possible. Prefer `_isRunning`, `hasChildren`, `canRebuild` and `shouldUpdate`. Avoid double negatives.
- Include units when ambiguous, e.g. `angleDegrees`, `bufferSizeBytes`. Suffix output and mutable input/output parameters with `Out` and `InOut`. Ordinary inputs need no suffix.
- Use scoped enums with an explicit engine underlying type and uppercase enumerators. Add `COUNT` only when enumeration, indexing or bounds checks need it. Avoid it for flags.

```cpp
enum class RebuildState : U8
{
    IDLE      = 0u,
    QUEUED    = 1u,
    RUNNING   = 2u,
    COMPLETED = 3u,
    COUNT
};
```

## C++ interfaces and lifetime

Prefer supported C++23 facilities when they improve clarity, correctness or performance. Keep template complexity and frame costs visible. Prefer guard clauses, omit redundant `else` after exits and keep ternaries simple and unnested. Extract cohesive operations when that improves reading, reuse or testing. Avoid arbitrary function lengths, trivial forwarding layers and speculative abstractions.

### Values and parameters

- Prefer explicit types when a return type carries meaning. Use `auto` for obvious construction or casts, iterators, lambdas, structured bindings and unwieldy types. Preserve intended references and constness.
- Declare one variable per statement. Attach `*`, `&` and `&&` to the type. Make locals, pointers, referred-to data, member functions and captures const where practical. Preserve intended moves.
- Omit top-level `const` on by-value parameters in separate declarations. Add it to unchanged inputs in definitions. Keep pointee and reference constness consistent in both.
- Pass cheap values by value, expensive read-only inputs by `const T&`, required mutable objects by `T&` and optional borrows by pointer. Prefer returning results. Use `std::span<const T>` and `std::string_view` or engine equivalents for borrowed ranges and strings. Keep the backing storage alive.
- Handle colours as whole `FColour3` or `FColour4` values through their `r`, `g`, `b`, `a` and `rgb` members, not `x`, `y`, `z` and `w`. Give colour conversion functions overloads for both types.
- Initialise members in class where practical. Initialise scalars explicitly, use `nullptr` for null pointers and braces for aggregates and default construction. Justify deliberate uninitialised storage. Match literal types, use a leading zero for fractions and avoid implicit narrowing.
- Follow the engine numeric and conversion rules in [AGENTS.md](../AGENTS.md#engineering-rules). Use named C++ casts when helpers do not apply. Prohibit C-style casts. Justify `reinterpret_cast` and `const_cast`. Prefer `std::bit_cast` for valid representation conversions.

```cpp
U32  count     = 0u;
F32  speed     = 0.f;
D64  scale     = 1.0;
bool isVisible = false;

BoundingBox bounds{};
float3      position{ 0.f, 0.5f, 1.f };
```

Use `[[nodiscard]]` where discarding a result likely signals an error. Use `noexcept` when the implementation and dependencies guarantee it. Prefer `constexpr` for suitable computations and `consteval` for mandatory compile-time evaluation. Mark overrides `override`, use `final` for intentional restrictions and `explicit` to prevent unintended conversions.

### Ownership and callbacks

- Prefer values and RAII. Borrow a required parent or context by reference when construction and teardown guarantee it outlives the borrower, e.g. `Kernel& _kernel`. Use raw pointers for optional borrows.
- For owned resources prefer existing handles, pools and allocation facilities. Otherwise use `std::unique_ptr` for exclusive ownership and `std::shared_ptr` only for genuinely shared lifetime. Transfer ownership through the appropriate owning type. Confine direct `new` and `delete` to dedicated ownership or allocation implementations.
- Prefer `MOV` and `FWD` where their semantics apply. Return eligible local values directly to preserve copy elision.
- Capture explicitly. Avoid blanket `[&]` and `[=]`. Check every borrowed capture, including `this`, through asynchronous completion. Own data that would otherwise expire.
- Check both captured data and callable storage for heap allocations. Keep captures small and prefer a direct callable or existing helper when it avoids allocation without undue complexity. For example, pass a lambda directly to [Parallel_For](../Source/Core/Headers/TaskPool.h) instead of first constructing a `DELEGATE`.

### Properties

Prefer the [property macro families](../Source/Platform/Headers/PlatformDataTypes.h) for simple accessors. Choose `PROPERTY_*`, `POINTER_*` or `REFERENCE_*` according to access and lifetime. Check the access section after expansion.

```cpp
PROPERTY_R( bool, isRunning, false );
PROPERTY_RW( F32, speed, 0.f );
PROPERTY_R_IW( U32, frameCount, 0u );
```

These provide public read access, public read/write access and public read with a protected setter, respectively. Use handwritten property-style accessors when validation, locking, notification, computation or ownership requires custom behaviour. Use descriptive verbs for operations such as `requestRebuild()`. Extend a macro family for a simple pattern with credible reuse across classes. Keep class-specific logic out of macros.

## Files and dependencies

- Name C++ files after their primary type or subsystem in PascalCase. Follow the local `Headers/` layout and established suffixes such as `Fwd`. Preserve existing notices. Put copyright before the guard. New headers use both `#pragma once` and a descriptive include guard.
- In implementation files include the corresponding header first, then local subsystem, other engine, third-party and platform-specific headers. Separate groups with blank lines and alphabetise within each where dependencies permit.
- Put standard-library headers in [the PCH](../Source/EngineIncludes_pch.h). Include project and third-party dependencies directly where used. Prefer existing forward-declaration headers or legal forward declarations. Move heavy dependencies into implementation files and avoid accidental transitive includes.
- Default to types and constants, construction and destruction, public methods, properties, protected and private methods, data members, then friends. Separate access sections. Preserve cohesion, initialisation order and memory layout.
- Put nontrivial implementations in `.cpp` files. Use `.inl` for substantial inline or template implementations. Keep trivial functions, properties and necessary compile-time definitions in headers. Avoid unnecessary `FORCE_INLINE`.

```cpp
// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NAVIGATION_REGION_REQUEST_H_
#define DVD_NAVIGATION_REGION_REQUEST_H_

namespace Divide
{
    struct RegionRequest;
}

#endif // DVD_NAVIGATION_REGION_REQUEST_H_
```

## Comments and failure handling

Explain non-obvious intent and constraints. Use `///` for public contracts needing explanation, including ownership, threading, units, preconditions and failure behaviour. Skip narration, decorative banners, commented-out code, change histories and agent conversations. Leave only actionable TODOs describing the limitation and remedy, linking an existing issue when possible. Remove temporary diagnostics and scaffolding.

Avoid exceptions in shipped game and engine code. Follow subsystem contracts. Return explicit results or error codes for expected failures, `std::optional` for absence and existing error types or `std::expected` for detailed failures. Contain unavoidable third-party exceptions at integration boundaries.

Follow [engine assertion and content recovery policy](../AGENTS.md#engineering-rules). When continuing is unsafe, log the fatal failure and perform controlled teardown where possible. Use engine logging for diagnostics with operation and resource context. Avoid repeated frame messages, unnecessary formatting and direct console or standard stream output.

## Localisation

- **Files and ownership**: Engine, editor, Project Manager and engine-log text under `Source/` must use keys in [Assets/Localisation/enGB.ini](../Assets/Localisation/enGB.ini). Game- and scene-specific text goes in `Projects/<Project>/Localisation/enGB.ini`, which layers over the engine table when that project loads so projects can be translated without exposing engine internals. Only game/scene code and project scripts may reference project-only keys.
- **Lookups**: Use `LOCALE_STR( "KEY" )` for console logs (prepends `[ Section ] `) and `LOCALE_TEXT( "KEY" )` for UI, HUD, tooltips and dialogs (value only). In the Project Manager launcher use `PM_TEXT` / `PM_FORMAT`. In Luau scripts call `getLocaleString( "KEY" )`.
- **Naming and placeholders**: Group entries under a subsystem `[Section]` (e.g. `[EditorMaterial]`, `[Rendering]`, `[WarScene]`) and use uppercase `SNAKE_CASE` keys (`LOG_`, `WARN_`, `ERROR_`, `EDITOR_<AREA>_`, `PM_`, or a scene/feature prefix). Use `{}` (`fmt`) placeholders for `Console::*fn`, `Util::StringFormat`, `PM_FORMAT` and `fmt::format`, and `%` (`printf`) specifiers only for `ImGui::Text*` / `ImGui::SetTooltip` varargs (escape literal `%` as `%%` there, and pass plain translated strings as `"%s"` or `TextUnformatted`). Translations and project overrides must preserve the base entry's placeholder count, order and kinds.
- **ImGui IDs**: Keep ImGui `###` / `##` suffixes out of `.ini` files. Use `ImGui::LocalisedLabel` or `ImGui::LocalisedIconLabel` ([ImGuiExtensions.h](../Source/Editor/Widgets/Headers/ImGuiExtensions.h)) for widgets whose text can repeat in one window or whose open/docking state must survive a translation.
- **What stays a literal**: Developer assertions, pre-`Locale` startup errors, lower-level `FileManagement` diagnostics, machine-parsed telemetry and smoke output, XML/config/ECS serialisation names, internal GPU/debug scope labels, and unit-test strings. Every key referenced in code must exist in the engine's or the project's `enGB.ini` (verified by [LocalizationTests.cpp](../Source/UnitTests/Test-Engine/LocalizationTests.cpp)).

## Shaders and scripts

Apply shared layout and naming conventions where the language permits. Preserve bindings, entry points and interface names. Respect language syntax, including `--` for Luau argument labels.

- **GLSL** uses camelCase functions and locals, PascalCase structures, uppercase constants and defines, sampler names such as `texAlbedo` and outputs such as `_colourOut`. Reuse [shared shader helpers](../Assets/Shaders/glsl/common/) and follow [descriptor and backend policy](../AGENTS.md#subsystem-boundaries). Name ambiguous coordinate spaces explicitly. Explain non-obvious maths. Preserve precision and numerical stability. Avoid redundant samples, calculations, divergence and unnecessary permutations. Evaluate optimisations against GPU behaviour.
- **Luau** favours local functions and variables in camelCase. Group editable tuning constants in uppercase. Annotate types where they clarify interfaces. Preserve engine callbacks and reload behaviour. Avoid table construction, allocations and repeated lookups per tick.
- **Other tooling** follows native conventions, including Python `snake_case`, PowerShell `Verb-Noun` commands and local CMake patterns. Apply the same readability, maintenance and failure-handling principles.

```glsl
if ( depth > maxDepth )
{
    return;
}
```

```luau
if isEnabled then
    updatePosition( nodeID, position )
end
```
