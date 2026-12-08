# Shaders and descriptors

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points

- `Source/Platform/Video/Shaders/ShaderProgram.cpp` loads shader source and manages compilation and caches.
- `GLSLToSPIRV.cpp` compiles Vulkan shader stages.
- `ShaderDataUploader.cpp` serializes reflection and shader data.
- `GFXDevice.cpp` registers descriptor bindings.
- `assets/shaders/glsl/` contains shader declarations and shared shader code.
- The OpenGL and Vulkan shader backends consume the shared program and descriptor data.

## Shader flow and caches

`ShaderCache::BackendDirectory` gives each render backend a separate cache
directory. `Tools/CheckAssetPaths.mjs` reports malformed shader atom include
directives with the source path and line number.

`ShaderProgram` loads GLSL, preprocesses it, creates SPIR-V where needed,
builds reflection data, and passes the results to the backend. OpenGL consumes
GLSL; Vulkan consumes SPIR-V. Reflection is shared by both.

Generated shader headers can contain configuration and feature limits. Send
each generated line through `AppendToShaderHeader` so its stage and content
contribute to the cache fingerprint. Bump the relevant cache version when
preprocessing, reflection, or compiled-binary semantics change.

OpenGL's SPIR-V ingestion path is not supported by the current configuration;
keep OpenGL on GLSL unless that path has been validated. Check
`XML/config.xml` and the shader cache settings before changing backend inputs.

Editing a shader atom recompiles every program that includes it.
`ShaderProgram::OnAtomChange` runs on the main thread, called from
`FileWatcherManager::update()` in the kernel loop, and scans each program's
`_usedAtomIDs` under a shared `s_programLock`. Loads run on loader tasks, so a
load builds the new atom set locally and publishes it under an exclusive
`s_programLock`; the scan never sees a set that is being rebuilt. A successful
load replaces the set. A failed load adds its atoms to the existing set, so
fixing the atom that broke the load still triggers a recompile.

Preprocessing must fail explicitly on missing shader sections, unresolved
includes, invalid reflection, or incompatible cache data. Do not silently drop
shader source or pass incomplete binary data to a backend.

Keep shader declarations, generated headers, reflection serialization, cache
compatibility, and both backend consumers consistent. A source change that
alters any of these contracts may require a cache-version update.

## Descriptor ownership and layout

The descriptor-set usage order reflects update frequency:

| Usage | Vulkan set index | Typical contents |
|---|---:|---|
| `PER_FRAME` | 0 | Environment and scene-wide data |
| `PER_PASS` | 1 | Pass inputs and lighting data |
| `PER_BATCH` | 2 | Camera, transforms, materials, and indirect commands |
| `PER_DRAW` | 3 | Material textures and per-draw data |

Use descriptor usage names in shaders, not raw set indices. Vulkan uses the
usage order directly; OpenGL flattens usage and slot into binding points.
`PER_DRAW` remains last. Changing the enum order requires updating serialized
reflection data.

Descriptor layouts and pipeline layouts are shared contracts. Keep shader
declarations, generated binding maps, reflection, and backend layout creation
in sync. Push descriptors are per-program; do not overwrite shared layouts with
program-specific layouts.

## Binding and cache lifetime

Material resource bindings are published as immutable revisions. Recorded
commands retain the revision they use, while package and view overrides remain
separate. Replacing a resource publishes a new revision; existing commands may
continue using the old one until their work completes.

`ResourceBindingHandle` owns one reference to a pooled `ResourceBindingSet`.
Copies increment the record's atomic count, moves transfer the reference, and
the final release destroys its retained textures before returning its pool
slot. Independent handles may be used on different threads. Concurrent writes
to the same handle require external synchronization. Borrowed record and slot
pointers must stay within the lifetime of an owning handle.

The ownership budget is one pointer per handle and one `U32` atomic per record,
with natural record alignment. Ownership adds no heap allocation once a pool
slot is available. Copies, moves and unchanged material refresh allocate no
heap memory. Texture retention logging and resource-cache deletion queues are
outside this guarantee. Pool growth may allocate a 256 KiB block when capacity
is exhausted. The pool mutex protects slot allocation and recycling;
texture retention and destruction run outside it. All handles must be released
before static pool teardown.

`Material::refreshResourceBindings` updates the package's existing handle under
the material texture lock. An unchanged cached publication needs only a pointer
comparison and performs no reference-count updates. Replacement releases the
package's previous publication after unlocking. The cache's existing
invalidation path may still release its own references under the texture lock.
If publication fails, refresh clears the package handle and returns false.
Commands continue to retain their own revisions until destruction.

Backend compiled-binding caches are non-owning. Their keys must identify the
resource revision and descriptor slot. A cache miss may cost work; a false hit
can bind stale resources. Clear these caches before tearing down the native
device or context.

Descriptor updates merge active slots until command-buffer flush. Omitted
slots can retain an earlier binding, so callers must explicitly replace slots
that are no longer valid. Fallback resolution may borrow an unchanged set or
use reusable scratch storage; scratch data must not outlive the synchronous
binding call.

Command coalescing must compare active bindings, not unused capacity. Reject
conflicting overlapping updates without partially changing the earlier
command. Keep resource ownership, binding state, and GPU completion as separate
concerns.

## Safe changes

When changing descriptor or shader bindings, review the complete path:

- `GFXDevice::initDescriptorSets()` and shader declarations.
- Generated headers, reflection data, and cache versions.
- OpenGL binding translation and Vulkan descriptor/push-descriptor layouts.
- Pipeline compatibility, dynamic offsets, and cache invalidation.
- Resource revisions, command-buffer ownership, and frame completion.

Use `Source/UnitTests/Test-Engine/ShaderCompilerTests.cpp` for shader and
reflection regressions. CPU-side checks do not replace backend execution or
image-based validation.
