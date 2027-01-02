# Divide component map

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Use the links to open the implementation. For terminology see the [glossary](../Glossary.md), for rationale see [decisions](../Decisions/README.md), and for tasks see [agent skills](../../AGENTS.md#task-guides).

## Startup and core

| Looking for | Start here |
|---|---|
| Build targets, presets and packages | [Root CMake](../../CMakeLists.txt) · [Source targets](../../Source/CMakeLists.txt) · [Presets](../../CMakePresets.json) · [vcpkg](../../vcpkg.json) · [Vendored libraries](../Dependencies.md) |
| Project Manager application | [Launcher](../../Source/ProjectManager/ProjectManager.cpp) · Windows [build](../../BUILD.bat) and [run](../../RUN.bat) · Linux and macOS [build](../../BUILD.sh) and [run](../../RUN.sh) |
| Engine executable and arguments | [main](../../Source/Executable/main.cpp) · [EngineMain](../../Source/EngineMain.cpp) · [EngineCommandLine](../../Source/Core/EngineCommandLine.cpp) · [StartupLaunch](../../Source/Core/StartupLaunch.cpp) |
| Lifecycle and simulation clock | [Application](../../Source/Core/Application.cpp) · [Kernel](../../Source/Core/Kernel.cpp) · [LoopTimingData](../../Source/Core/Headers/LoopTimingData.h) · [PlatformContext](../../Source/Core/PlatformContext.cpp) |
| Constants and settings | [EngineConfig](../../Source/EngineConfig.h) · [Configuration](../../Source/Core/Configuration.cpp) · [Runtime XML](../../Config/Config.xml) |
| Types, assertions and maths | [PlatformDataTypes](../../Source/Platform/Headers/PlatformDataTypes.h) · [PlatformDefines](../../Source/Platform/Headers/PlatformDefines.h) · [Math](../../Source/Core/Math/) |
| Threading and tasks | [TaskPool](../../Source/Core/TaskPool.cpp) · [Task](../../Source/Platform/Threading/Headers/Task.h) · [ParallelSort](../../Source/Core/Headers/ParallelSort.h) |
| Memory and object lifetime | [FrameArena](../../Source/Core/Memory/FrameArena.cpp) · [FrameContainers](../../Source/Core/Memory/Headers/FrameContainers.h) · [ObjectPool](../../Source/Core/Headers/ObjectPool.h) · [AllocationTracker](../../Source/Core/Memory/AllocationTracker.cpp) |
| Files, watches and persistence | [FileManagement](../../Source/Platform/File/Headers/FileManagement.h) · [FileWatcherManager](../../Source/Platform/File/FileWatcherManager.cpp) · [XML](../../Source/Utility/Headers/XMLNode.h) · [Serialisers](../../Source/Utility/XMLParser.cpp) · [ByteBuffer](../../Source/Core/ByteBuffer.cpp) |
| Console and localisation | [Console](../../Source/Core/Console.cpp) · [Localization](../../Source/Utility/Localization.cpp) · [Strings](../../Assets/Localisation/) |

## Projects and simulation

| Looking for | Start here |
|---|---|
| Projects and scene selection | [Project data](../../Projects/) · [Engine ProjectManager](../../Source/Managers/ProjectManager.cpp) · [ScenePool](../../Source/Scenes/ScenePool.cpp) |
| Scene logic and loading | [Scene](../../Source/Scenes/Scene.cpp) · [SceneLoadState](../../Source/Scenes/Headers/SceneLoadState.h) · [Scene implementations](../../Source/Scenes/) |
| Hierarchy and notifications | [SceneGraph](../../Source/Graphs/SceneGraph.cpp) · [SceneGraphNode](../../Source/Graphs/Headers/SceneGraphNode.h) · [SceneNode](../../Source/Graphs/Headers/SceneNode.h) · [Notifications](../../Source/Graphs/Headers/SceneNodeNotifications.h) |
| Components, transforms and bounds | [Components](../../Source/ECS/Components/) · [ECSManager](../../Source/ECS/Systems/ECSManager.cpp) · [TransformSystem](../../Source/ECS/Systems/TransformSystem.cpp) · [BoundsSystem](../../Source/ECS/Systems/BoundsSystem.cpp) |
| Play, Pause, Stop and simulation reset | [SimulationBaseline](../../Source/Scenes/SimulationBaseline.cpp) · [Scene](../../Source/Scenes/Scene.cpp) · [Scene View controls](../../Source/Editor/Widgets/DockedWindows/SceneViewWindow.cpp) · [Tests](../../Source/UnitTests/Test-Engine/SimulationBaselineTests.cpp) · [Decision 0020](../Decisions/0020-simulation-reset.md) |
| Physics, collisions and ray queries | [PXDevice](../../Source/Physics/PXDevice.cpp) · [Jolt](../../Source/Physics/Jolt/Jolt.cpp) · [PhysicsAsset](../../Source/Physics/PhysicsAsset.cpp) · [RigidBodySystem](../../Source/ECS/Systems/RigidBodySystem.cpp) · [Characters](../../Source/Physics/PhysicsCharacter.cpp) · [Ragdolls](../../Source/Physics/Jolt/JoltRagdoll.cpp) · [PhysicsPlayTools](../../Source/Scenes/PhysicsPlayTools.cpp) · [SelectionPicker](../../Source/Scenes/SelectionPicking.cpp) |
| AI and navigation | [AIManager](../../Source/AI/AIManager.cpp) · [Units](../../Source/Dynamics/Entities/Units/) · [NavMesh](../../Source/AI/PathFinding/NavMeshes/NavMesh.cpp) · [DivideTileCache](../../Source/AI/PathFinding/NavMeshes/DetourTileCache/DivideTileCache.cpp) · [Crowds](../../Source/AI/PathFinding/DivideCrowd.cpp) |
| Luau | [Script](../../Source/Scripting/Script.cpp) · [GameScript](../../Source/Scripting/GameScript.cpp) · [Scene bindings](../../Source/Scripting/SceneScriptBindings.cpp) · [Decal example](../../Projects/Rendering%20Experiments/Scenes/TestDecals/scripts/impacts.luau) |
| Networking | [Client](../../Source/Networking/Client.cpp) · [Server](../../Source/Networking/Server.cpp) · [Connection](../../Source/Networking/Connection.cpp) · [Packets](../../Source/Networking/NetworkPacket.cpp) · [File transfer rules](../../Source/Networking/FileTransfer.cpp) · [Message channels](../../Source/Networking/NetChannel.cpp) · [Datagram links](../../Source/Networking/NetLink.cpp) · [Bit packets](../../Source/Networking/Headers/BitPacket.h) · [Wire types](../../Source/Networking/Headers/WireTypes.h) |

## Assets and world

| Looking for | Start here |
|---|---|
| Resource descriptors, handles and cache | [Resource](../../Source/Core/Resources/Headers/Resource.h) · [ResourceCache](../../Source/Core/Resources/Headers/ResourceCache.inl) |
| Model import, geometry caches and animation | [DVDConverter](../../Source/Geometry/Importer/DVDConverter.cpp) · [MeshImporter](../../Source/Geometry/Importer/MeshImporter.cpp) · [Animations](../../Source/Geometry/Animations/) · [Shapes](../../Source/Geometry/Shapes/) |
| Images and texture caches | [ImageTools](../../Source/Utility/ImageTools.cpp) · [TextureCompression](../../Source/Utility/TextureCompression.cpp) · [SourceIndex](../../Source/Utility/SourceIndex.cpp) · [Texture](../../Source/Platform/Video/Textures/Texture.cpp) |
| Materials and lighting inputs | [Material](../../Source/Geometry/Material/Material.cpp) · [Legacy conversion](../../Source/Geometry/Material/Headers/LegacyMaterialConversion.h) · [Material extensions](../../Source/Geometry/Material/Headers/MaterialExtensions.h) · [Material appearance](../../Source/Geometry/Material/Headers/MaterialAppearance.h) · [Material window](../../Source/Editor/Widgets/DockedWindows/MaterialWindow.cpp) · [Material shaders](../../Assets/Shaders/glsl/fragmentatoms/) |
| Environment and effects | [Sky](../../Source/Environment/Sky/) · [Terrain](../../Source/Environment/Terrain/) · [Vegetation](../../Source/Environment/Vegetation/) · [Water](../../Source/Environment/Water/) · [Particles](../../Source/Dynamics/Entities/Particles/) |
| Audio | [SFXDevice](../../Source/Platform/Audio/SFXDevice.cpp) · [Backend interface](../../Source/Platform/Audio/Headers/AudioAPIWrapper.h) · [SDL mixer](../../Source/Platform/Audio/sdl_mixer/SDLWrapper.cpp) |

## Rendering

| Looking for | Start here |
|---|---|
| Stages, passes and views | [RenderPassManager](../../Source/Managers/RenderPassManager.cpp) · [RenderStagePass](../../Source/Platform/Video/Headers/RenderStagePass.h) · [RenderPassExecutor](../../Source/Rendering/RenderPass/RenderPassExecutor.cpp) |
| Visibility, ordering and draws | [Culler](../../Source/Rendering/RenderPass/RenderPassCuller.cpp) · [RenderBin](../../Source/Rendering/RenderPass/RenderBin.cpp) · [RenderingComponent](../../Source/ECS/Components/RenderingComponent.cpp) · [RenderPackage](../../Source/Platform/Video/Headers/RenderPackage.h) · [RenderPackageTable](../../Source/Platform/Video/Headers/RenderPackageTable.h) |
| Lighting, shadows and probes | [Renderer](../../Source/Rendering/Renderer.cpp) · [Light pool](../../Source/Rendering/Lighting/LightPool.cpp) · [Scene lighting inputs](../../Source/Rendering/Lighting/Headers/LightingFrame.h) · [Cluster culling](../../Assets/Shaders/glsl/lightCull.glsl) · [Probes](../../Source/Scenes/SceneEnvironmentProbePool.cpp) · [Planar reflections](../../Source/Rendering/RenderPass/PlanarReflector.cpp) |
| Clustered decals | [Pool and store](../../Source/Rendering/Decals/) · [Runtime spawning](../../Source/Rendering/Decals/Headers/DecalSpawnQueue.h) · [View policy](../../Source/Rendering/Decals/Headers/DecalTypes.h) · [Projection](../../Assets/Shaders/glsl/common/decalMath.cmn) · [Culling](../../Assets/Shaders/glsl/lightCull.glsl) · [Shading](../../Assets/Shaders/glsl/fragmentatoms/decals.frag) · [Material hook](../../Assets/Shaders/glsl/fragmentatoms/materialData.frag) · [Definition assets](../../Source/Rendering/Decals/Headers/DecalDefinitionAsset.h) · [Component](../../Source/ECS/Components/Headers/DecalComponent.h) · [Component sync](../../Source/ECS/Systems/Headers/DecalSystem.h) · [Greybox content](../../Tools/Assets/GenerateDecalGreybox.py) · [Heat map](../../Assets/Shaders/glsl/fragmentatoms/debug.frag) · [Tests](../../Source/UnitTests/Test-Engine/DecalTests.cpp) · [Maths tests](../../Source/UnitTests/Test-Engine/DecalMathTests.cpp) · [TestDecals](../../Source/Scenes/TestDecals/) |
| Heat haze | [Volumes and view policy](../../Source/Rendering/HeatHaze/) · [Component](../../Source/ECS/Components/Headers/HeatHazeComponent.h) · [Gathering](../../Source/ECS/Systems/Headers/HeatHazeSystem.h) · [Pass](../../Source/Rendering/PostFX/CustomOperators/HeatHazePreRenderOperator.cpp) · [Shader](../../Assets/Shaders/glsl/heatHaze.glsl) · [Overlay marking](../../Assets/Shaders/glsl/common/overlayAlpha.cmn) · [Tests](../../Source/UnitTests/Test-Engine/HeatHazeTests.cpp) · [Decision](../Decisions/0073-localised-refraction.md) |
| Parallax occlusion mapping | [March template](../../Assets/Shaders/glsl/common/parallaxMarch.cmn) · [Maths](../../Assets/Shaders/glsl/common/parallaxMath.cmn) · [Array instantiation](../../Assets/Shaders/glsl/fragmentatoms/parallax.frag) · [Mesh](../../Assets/Shaders/glsl/fragmentatoms/meshParallax.frag) · [Decals](../../Assets/Shaders/glsl/fragmentatoms/decalParallax.frag) · [Terrain](../../Assets/Shaders/glsl/fragmentatoms/terrainParallax.frag) · [Tests](../../Source/UnitTests/Test-Engine/ParallaxMathTests.cpp) |
| Camera, tracks and post-processing | [Camera](../../Source/Rendering/Camera/Camera.cpp) · [CameraTrack](../../Source/Rendering/Camera/CameraTrack.cpp) · [CameraAnimator](../../Source/Rendering/Camera/CameraAnimator.cpp) · [PostFX](../../Source/Rendering/PostFX/) |
| Depth convention | [DepthConvention](../../Source/Platform/Video/Headers/DepthConvention.h) · [Shader helpers](../../Assets/Shaders/glsl/common/depthConvention.cmn) · [Tests and shader guard](../../Source/UnitTests/Test-Engine/DepthConventionTests.cpp) · [TestDepthPrecision](../../Projects/Rendering%20Experiments/Scenes/TestDepthPrecision/) · [Sweep track](../../Tools/Smoke/CameraTracks/depth-precision-sweep.camtrack) · [Decision](../Decisions/0021-depth-convention.md) |
| Commands and pipeline state | [GFXDevice](../../Source/Platform/Video/GFXDevice.cpp) · [CommandBuffer](../../Source/Platform/Video/CommandBuffer.cpp) · [Pipeline](../../Source/Platform/Video/Pipeline.cpp) · [RenderStateBlock](../../Source/Platform/Video/RenderStateBlock.cpp) |
| Shader sources, compilation and reflection | [GLSL](../../Assets/Shaders/glsl/) · [ShaderComputeQueue](../../Source/Geometry/Material/ShaderComputeQueue.cpp) · [ShaderProgram](../../Source/Platform/Video/Shaders/ShaderProgram.cpp) · [GLSLToSPIRV](../../Source/Platform/Video/Shaders/GLSLToSPIRV.cpp) |
| Descriptors and shader data | [DescriptorSets](../../Source/Platform/Video/DescriptorSets.cpp) · [ShaderDataUploader](../../Source/Platform/Video/Shaders/ShaderDataUploader.cpp) · [SceneShaderData](../../Source/Scenes/SceneShaderData.cpp) |
| Buffers, render targets and adapters | [Buffers](../../Source/Platform/Video/Buffers/) · [GFXRTPool](../../Source/Platform/Video/GFXRTPool.cpp) · [Planar reflection and refraction targets](../../Source/Platform/Video/PlanarTargets.cpp) · [GPUAdapter](../../Source/Platform/Video/Headers/GPUAdapter.h) |
| Backend-specific work | [Vulkan](../../Source/Platform/Video/RenderBackend/Vulkan/VKWrapper.cpp) · [vkDevice](../../Source/Platform/Video/RenderBackend/Vulkan/vkDevice.cpp) · [OpenGL](../../Source/Platform/Video/RenderBackend/OpenGL/GLWrapper.cpp) |

## Platform and editor

| Looking for | Start here |
|---|---|
| Displays and windows | [DisplayManager](../../Source/Core/DisplayManager.cpp) · [WindowManager](../../Source/Core/WindowManager.cpp) · [DisplayWindow](../../Source/Platform/DisplayWindow.cpp) |
| Input and mouse capture | [SDLEventManager](../../Source/Platform/SDLEventManager.cpp) · [InputHandler](../../Source/Platform/Input/InputHandler.cpp) · [SceneInput](../../Source/Scenes/SceneInput.cpp) · [CameraLookLock](../../Source/Scenes/Headers/CameraLookLock.h) · [Bindings](../../Config/KeyBindings.xml) |
| Input recording and input scripts | [Recorder and player](../../Source/Core/InputRecording.cpp) · [Text form](../../Source/Core/InputScript.cpp) · [Tests](../../Source/UnitTests/Test-Engine/InputScriptTests.cpp) · [Decision](../Decisions/0048-input-recording-and-playback.md) |
| Game UI and text | [GUI](../../Source/GUI/GUI.cpp) · [GUIText](../../Source/GUI/GUIText.cpp) · [TextLabel](../../Source/Utility/TextLabel.cpp) |
| Editor, docking and undo | [Editor](../../Source/Editor/Editor.cpp) · [Appearance](../../Source/Editor/Headers/EditorAppearance.h) · [Docked windows](../../Source/Editor/Widgets/DockedWindows/) · [Gizmo](../../Source/Editor/Widgets/Gizmo.cpp) · [UndoManager](../../Source/Editor/UndoManager.cpp) · [Settings](../../Config/Editor/Editor.xml) |
| Adding nodes to a scene | [Catalogue](../../Source/Editor/NodeCatalogue.cpp) · [Creator](../../Source/Editor/NodeCreator.cpp) · [Menu](../../Source/Editor/Widgets/AddNodeMenu.cpp) · [Templates](../../Assets/NodeTemplates/) · [Tests](../../Source/UnitTests/Test-Engine/NodeCatalogueTests.cpp) · [Decision 0071](../Decisions/0071-adding-scene-nodes.md) |

## Validation

| Looking for | Start here |
|---|---|
| Catch2 | [Engine tests](../../Source/UnitTests/Test-Engine/) · [Platform tests](../../Source/UnitTests/Test-Platform/) · [Test entry](../../Source/UnitTests/main.cpp) |
| Smoke runs and captures | [Supervisor](../../Tools/Smoke/FrameworkSmokeTest.ps1) · [RenderSmokeTest](../../Source/Core/RenderSmokeTest.cpp) · [Frame capture writer](../../Source/Core/FrameCaptureWriter.cpp) · [Camera script](../../Source/Core/SmokeCameraScript.cpp) · [Frame comparison](../../Tools/Smoke/SmokeFrameDiff.ps1) |
| Test scenes | [Feature Tests](../../Projects/Feature%20Tests/Scenes/) · [Rendering Experiments](../../Projects/Rendering%20Experiments/Scenes/) · [WarScene](../../Projects/Games/Scenes/WarScene/) |
| Profiling and CI | [Profiler](../../Source/Core/Profiler.cpp) · [Optick tools](../../Tools/Profiling/) · [Workflows](../../.github/workflows/) |
