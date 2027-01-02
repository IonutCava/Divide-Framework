# Divide glossary

<!-- Copyright (c) 2026 DIVIDE-Studio -->

For source locations, use the [component map](Architecture/index.md).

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
| Generated node | A scene graph node that a model creates for its own hierarchy on load. Saves mark it `generated="true"`, and loading applies the saved state to the model's node instead of creating another. |
| `SGNComponent` | An ECS component attached to a scene graph node. |
| Scene View | The editor viewport for the active scene. |
| Gameplay camera | A player's camera, or the scene's override for it. Only gameplay writes it. |
| Display camera | The camera a view renders and picks through: the editor camera while editing, otherwise the gameplay camera. |
| Solution Explorer | The editor's tree of scene objects. |
| `PXDevice` | The engine's physics service. |
| Non-blocking body | A simulated physics body that only static bodies stop, not moving platforms or doors, and that ray queries miss unless asked for it (`GROUP_NON_BLOCKING`). |
| Ragdoll | A set of physics bodies held together by joints, which falls limp and never affects gameplay (`PhysicsRagdoll`). |
| Physics play tools | The editor build's tool for dragging, poking and spawning physics bodies in a running scene that opts in (`PhysicsPlayTools`). |
| Selection pick | A point or rectangle query that finds the nodes a player or the editor can select, with collision shapes hiding what is behind them (`SelectionPicker`). |
| Highlight channel | The outline colour of a node: hover, selection or one a game assigns, such as a team (`Config::Stencil`). |
| Unique material | A material that "Apply to all" on another object leaves alone (`Material::unique`). |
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
| Input script | The `.inputscript` text form of recorded or authored keyboard and mouse input, replayed through the Kernel one fixed tick at a time. |
| Frame arena | Temporary storage whose lifetime ends at its owner's next arena reset. |
| Frame in flight | A submitted frame whose GPU work may still use its resources. |
| Mid-frame allocation gate | The smoke check for allocation tracking coverage and disallowed allocations during measured frames. |
| `Handle<T>` | A typed reference to a pool slot and its generation. |
| `ResourceDescriptor` | The description of a resource request, including the properties that distinguish variants. |
| `ResourcePath` | Divide's path value for files and directories. |
| `DVDGeom` / `DVDAnim` | Divide's local geometry and animation cache formats. |
| Cook | Converting a source asset into the cached form the runtime loads, such as a DDS texture or a `DVDGeom` file. |
| Source index | The persistent record of source file content hashes that cooked cache keys are built from (`SourceIndex`). |

## Animation

| Term | Meaning in Divide |
|---|---|
| Joint | One entry of a model's flat skeleton, stored after its parent. |
| Skin palette | One skinning transform per skinned joint for the current pose; the only animation data skinning reads. |
| Clip | An animation stored as parent-relative joint transforms on a uniform sample grid. |
| Pose source | What produces a character's pose: *baked* from clips, times and weights, or *live* on the CPU with IK or ragdoll stages. |
| Skinned vertex pool | GPU buffer of finished vertices, one block for each mesh in each pose; every pass that draws a character reads them there. |
| Cull box | A joint-space box around every bind-pose vertex a palette entry influences. Posed cull boxes bound the skinned mesh. |
| Hit box | A joint-space box around the vertices a palette entry influences most. A posed hit box is a hit volume. |
| Hit volume tag | The game-defined label a model's import settings give a bone's hit volume, such as `head`. |
| Greybox character | The procedural skinned test character with configurable joint, vertex and clip counts. |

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
| `PlanarReflector` | Renders the scene mirrored about a plane into a planar reflection target, for water, mirrors and other flat reflectors. |
| `DecalPool` | A scene's collection of projected decals and their shared definitions. |
| Decal definition | The appearance and priority shared by a set of decals, described in one descriptor file. |
| Decal placement | One oriented projection box that references a decal definition. |
| `DecalComponent` | A scene node component that places one authored decal at the node's transform. |
| Environment field | A low-resolution map of one measure of a terrain, such as slope or wetness, built while vegetation is placed (`TerrainFields`). |
| Placement rule | Terrain descriptor data that says how well vegetation does across the values of environment fields (`VegetationPlacementRules`). |
| Suitability map | A placement rule's answer at every texel of the environment fields, from nothing grows to grows at its best. |
| Forest mask | A painted image of where a terrain's forest is wanted. Placement softens and bends its edge and thins trees across it. |
| Tree lattice | The world grid that offers a terrain placed by rules one candidate tree per cell (`TreeCandidate`). |
| Vegetation census | What a terrain placed, kept after its instances move to the GPU: trees by mesh and grass by layer, counted per cell of a coarse grid (`VegetationCensus`). |
| Canopy | The share of the ground under the crowns of a terrain's placed trees: the environment field grass rules read for shade. |
| Heat haze volume | A box or sphere of shimmering air that bends the picture behind it (`HeatHazeComponent`). |
| Reveal | The transition from the startup splash to the scene. |
| Diagnostic run | A targeted smoke run for investigation or a quick PR check. |
| Acceptance run | A full smoke run for merge validation under normal rendering conditions. |
