# Divide glossary

<!-- Copyright (c) 2026 DIVIDE-Studio -->

For source locations, use the [component map](docs/architecture/index.md).

## Engine and scenes

| Term | Meaning in Divide |
|---|---|
| `Attorney` | A class that grants selected callers narrow access to a type's internals. |
| `Kernel` | The engine coordinator for application lifetime and the main loop. |
| `PlatformContext` | The engine's collection of device services and worker pools. |
| Project | A named set of scenes and startup settings under `Projects/`. |
| Project Manager | The standalone launcher. `Divide::ProjectManager` is the in-engine manager for projects and active scenes. |
| `ScenePool` | A project's collection of scene instances and their lifetime management. |
| `SceneNode` | A reusable scene resource, such as a mesh. |
| `SceneGraphNode` (SGN) | One placement of a scene resource in a hierarchy, with its own identity and components. |
| `SGNComponent` | An ECS component attached to a scene graph node. |
| Scene View | The editor viewport for the active scene. |
| Gameplay camera | A player's camera, or the scene's override for it. Only gameplay writes it. |
| Display camera | The camera a view renders and picks through: the editor camera while editing, otherwise the gameplay camera. |
| Solution Explorer | The editor's tree of scene objects. |
| `PXDevice` | The engine's physics service. |
| Physics play tools | The editor build's tool for dragging, poking and spawning physics bodies in a running scene (`PhysicsPlayTools`). |
| `SFXDevice` | The engine's sound and music service. |
| `Script` | An isolated Luau environment for a script and its engine bindings. |

## Time and storage

| Term | Meaning in Divide |
|---|---|
| Fixed tick | One simulation interval, independent of the number of images displayed. |
| Game time | The simulation clock, which can pause while application time advances. |
| Simulation state | Stopped, Playing or Paused. Stopped and Paused are editor edit states; Stopped shows the scene defaults. |
| Scene defaults | The authored scene: its XML plus every editor edit, never simulated values. |
| Simulation baseline | A scene's stored defaults while its simulation runs. |
| Simulation reset | Restoring a scene to its defaults in place, at the next frame start. |
| Present | One displayed frame counted by the smoke runner. |
| Frame arena | Temporary storage whose lifetime ends at its owner's next arena reset. |
| Frame in flight | A submitted frame whose GPU work may still use its resources. |
| Mid-frame allocation gate | The smoke check for allocation tracking coverage and disallowed allocations during measured frames. |
| `Handle<T>` | A typed reference to a pool slot and its generation. |
| `ResourceDescriptor` | The description of a resource request, including the properties that distinguish variants. |
| `ResourcePath` | Divide's path value for files and directories. |
| `DVDGeom` / `DVDAnim` | Divide's local geometry and animation cache formats. |
| Cook | Converting a source asset into the cached form the runtime loads, such as a DDS texture or a `DVDGeom` file. |
| Source index | The persistent record of source file content hashes that cooked cache keys are built from (`SourceIndex`). |

## Rendering and validation

| Term | Meaning in Divide |
|---|---|
| `GFXDevice` | The engine's graphics interface shared across backends. |
| Render stage | The purpose of a view, such as display, shadow or reflection. |
| Render pass | A rendering operation within a stage, such as a depth pre-pass. |
| `RenderStagePass` | A particular stage and pass, including its variant and indices. |
| `RenderBin` | A group of render items with a common ordering policy. |
| `RenderPackage` | The draw or compute work and associated state prepared for submission. |
| `GFXRTPool` | The graphics device's render target pool. |
| `DecalPool` | A scene's collection of projected decals and their shared definitions. |
| Decal definition | The appearance and priority shared by a set of decals. |
| Decal placement | One oriented projection box that references a decal definition. |
| Reveal | The transition from the startup splash to the scene. |
| Diagnostic run | A targeted smoke run for investigation or a quick PR check. |
| Acceptance run | A full smoke run for merge validation under normal rendering conditions. |
