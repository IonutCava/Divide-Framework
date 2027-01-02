<!-- Copyright (c) 2026 DIVIDE-Studio -->
[![Windows](https://img.shields.io/github/actions/workflow/status/IonutCava/Divide-Framework/Master-Windows.yml?branch=master&label=Windows&logo=github)](https://github.com/IonutCava/Divide-Framework/actions/workflows/Master-Windows.yml)
[![Linux](https://img.shields.io/github/actions/workflow/status/IonutCava/Divide-Framework/Master-Linux.yml?branch=master&label=Linux&logo=github)](https://github.com/IonutCava/Divide-Framework/actions/workflows/Master-Linux.yml)
[![macOS arm64](https://img.shields.io/github/actions/workflow/status/IonutCava/Divide-Framework/Master-MacOS-arm64.yml?branch=master&label=macOS%20arm64&logo=github)](https://github.com/IonutCava/Divide-Framework/actions/workflows/Master-MacOS-arm64.yml)
[![macOS x64](https://img.shields.io/github/actions/workflow/status/IonutCava/Divide-Framework/Master-MacOS-x86_64.yml?branch=master&label=macOS%20x64&logo=github)](https://github.com/IonutCava/Divide-Framework/actions/workflows/Master-MacOS-x86_64.yml)

# Divide-Framework [![MIT Licensed](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE) [![Sponsor](https://img.shields.io/github/sponsors/IonutCava?label=Sponsor&logo=githubsponsors)](https://github.com/sponsors/IonutCava)

Website: [divide-studio.com](https://www.divide-studio.com) · [Media Gallery](https://divide-studio.co.uk/index.php/media-gallery) · [Doxygen](https://www.divide-studio.co.uk/DoxyGen/index.html)

YouTube: [@DivideStudio](https://www.youtube.com/@DivideStudio) · ~~X~~Twitter: [x.com/ionutcava](https://x.com/ionutcava)

>[!IMPORTANT]
>I now use AI-powered tools to assist with development. Every change goes through a full harness with cross-provider reviews, smoke/functional/unit tests, golden captures, performance and memory-usage gates, etc., before stopping at the human review stage.
>I've been working on this engine for ~15 years or so and was about to abandon it otherwise. I still review all the code going in and work on individual pieces of functionality instead of sloping games and demos, but I know some people dislike that, so please be aware.

## The How and the Why
Yup, YAGE. Yet Another Game Engine. A toy engine, mind you, never intended for general release or for anything people will ever need support with.
It is something I use to experiment, learn new things, practice, prototype, and eventually try to ship a game or two using it.

This code started during my first days in university. The first iteration looked like this: [YouTube link](https://www.youtube.com/watch?v=VWNjdmhz-lM).

Next to no programming experience, and it shows in the parts of code that have survived since then (all the SceneNode and Resource stuff). Started with a lot of OOP and "Clean Code" with C++98 and currently developed using as much DoD as possible (basic structs and enums, inheritance mostly for interfaces or restrictions {NonCopyable, NonMovable, etc}) but with C++23 for ease of use (constexpr and concepts over templates, threading and filesystem built-in, lambdas over function pointers, etc.).

It got me through learning old-school OpenGL (1.x, 2.x), core GL (3.x, 4.x) and some AZDO techniques (indirect rendering, bindless textures, persistently mapped buffers, etc.).
Currently using it to learn and experiment with modern rendering APIs (Vulkan 1.4 is the minimum supported Vulkan version; why would I learn about framebuffers, subpasses and renderpasses now? Maybe for mobile, but I don't see myself doing that now, and if I did, I'd learn that as required).

The reasons it's published on GitHub are:
* So I can store the code somewhere central and keep track of changes.
* If people do as I do and search for various things (functions, enums, etc.) on GitHub, maybe my code can help.
* If anyone is struggling with solving a problem that I already banged my head against, feel free to get inspired by it.

If you plan to use any parts of this code in a commercial product, a couple of things:
* Are you sure?
* Please let me know, as I'm curious to see where and why, and I'd highly appreciate it.

## Showcase

### Feature Clips

| Neon Alley · Real-time lighting *(showcase)* | Canopy · Forest flyover |
| :---: | :---: |
| ![Neon Alley power failure](https://divide-studio.co.uk/images/divide_framework/showcase-neon-circuit-v2b.gif) | ![Canopy flyover](https://divide-studio.co.uk/images/divide_framework/showcase-canopy-flight.gif) |
| **Jolt rigid bodies & per-object motion blur** | **Clustered normal-mapped decals** |
| ![Rigid bodies with per-object motion blur](https://divide-studio.co.uk/images/divide_framework/loop-physics-blur.gif) | ![Normal-mapped decals](https://divide-studio.co.uk/images/divide_framework/loop-decals-normals.gif) |
| **Emissive materials, bloom & SSR** | **Editor · Node preview** |
| ![Emissive materials bloom and SSR](https://divide-studio.co.uk/images/divide_framework/loop-bloom-ssr.gif) | ![Editor node preview](https://divide-studio.co.uk/images/divide_framework/loop-node-preview.gif) |

### Screenshots

| Neon Alley · Real-time lighting *(showcase)* | Canopy · Terrain & instanced vegetation |
| :---: | :---: |
| ![Neon Alley](https://divide-studio.co.uk/images/divide_framework/showcase-neon-alley-v2b.webp) | ![Canopy vegetation](https://divide-studio.co.uk/images/divide_framework/showcase-canopy.webp) |
| **Rectangular area light & contact-hardening shadows** | **Global illumination · Sealed room** *(experimental)* |
| ![Rectangular area light](https://divide-studio.co.uk/images/divide_framework/showcase-light-rectangle.webp) | ![Global illumination sealed room](https://divide-studio.co.uk/images/divide_framework/showcase-gi-sealed-room-v2.webp) |
| **glTF 2.0 PBR ("A Beautiful Game")** | **TestPBR · Metallic & roughness chart** |
| ![glTF PBR camera orbit](https://divide-studio.co.uk/images/divide_framework/showcase-camera-orbit.webp) | ![TestPBR materials](https://divide-studio.co.uk/images/divide_framework/showcase-testpbr.webp) |
| **God rays · Sponza** | **Volumetric lighting · Sponza** |
| ![God rays Sponza](https://divide-studio.co.uk/images/divide_framework/showcase-god-rays.webp) | ![Volumetric lighting Sponza](https://divide-studio.co.uk/images/divide_framework/showcase-volumetrics.webp) |
| **Bokeh depth of field · Neon Alley** | **Mirrors, reflection probe & polished floor** |
| ![Bokeh depth of field](https://divide-studio.co.uk/images/divide_framework/showcase-bokeh.webp) | ![Mirrors, reflection probe and polished floor](https://divide-studio.co.uk/images/divide_framework/showcase-reflections.webp) |
| **Night sky & detailed moonlight** | **GPU-tessellated terrain wireframe** |
| ![Moonlight](https://divide-studio.co.uk/images/divide_framework/showcase-moonlight.webp) | ![Terrain tessellated triangles](https://divide-studio.co.uk/images/divide_framework/showcase-triangles.webp) |
| **Recast/Detour navigation mesh & pathfinding** | **Parallax occlusion mapping** |
| ![Navigation mesh and route](https://divide-studio.co.uk/images/divide_framework/showcase-navigation.webp) | ![Parallax occlusion mapping](https://divide-studio.co.uk/images/divide_framework/showcase-parallax.webp) |
| **Editor · Divide Dark theme & docking** | **Editor · Divide Light theme** |
| ![Editor dark theme](https://divide-studio.co.uk/images/divide_framework/showcase-editor-dark.webp) | ![Editor light theme](https://divide-studio.co.uk/images/divide_framework/showcase-editor-light.webp) |

More screenshots, full-size clips (including underwater caustics, 90 animated characters, and day/night loops), interactive before/after comparisons, and videos are hosted in the [Media Gallery](https://divide-studio.co.uk/index.php/media-gallery) ([Clips](https://divide-studio.co.uk/index.php/media-gallery?media=gifs) · [Interactive](https://divide-studio.co.uk/index.php/media-gallery?media=interactive) · [Videos](https://divide-studio.co.uk/index.php/media-gallery?media=videos)).

## Features

See the [component map](Docs/Architecture/index.md) for source locations, the [glossary](Docs/Glossary.md) for terminology, and [Docs/Decisions](Docs/Decisions/README.md) for architectural decisions.

### Rendering & Lighting
* **Dual rendering backends:** Vulkan 1.4 (dynamic rendering, VMA, vk-bootstrap, GLSL-to-SPIR-V with SPIRV-Reflect) and OpenGL 4.6 (AZDO), plus early NVIDIA NRI scaffolding
* **Clustered Forward+ PBR pipeline:** metallic-roughness materials, glTF 2.0 import (Assimp + Draco, per-axis wrap/filter modes, material factors, alpha cutoff, 16-bit vertex colours), automatic legacy Blinn-Phong-to-PBR conversion, and opt-in specular anti-aliasing
* **Lighting & shadows:** directional, point, spot, and rectangular area lights; contact-hardening local shadows; 4-cascade Cascaded Shadow Maps (CSM) with depth-aware filtering; cubemap/spot shadow maps; HDR sky and environment reflection probes
* **Surface & transparency features:** clustered normal-mapped decals (with heat-map debug view), shared Parallax Occlusion Mapping (POM) shader core, and stencil-masked Weighted Blended Order-Independent Transparency (WBOIT)
* **Post-processing:** physically based bloom, Screen-Space Reflections (SSR), SSAO, volumetric scattering & god rays, depth of field, per-object motion blur, post-AA, tone mapping, and scene-owned screen fades

### World, Environment & Animation
* **Terrain & vegetation:** quadtree / tile-ring GPU-tessellated terrain (with eye-driven shadow-caster tessellation) and instanced vegetation with LODs and wind sway
* **Sky & water:** dynamic day/night cycle with sun, detailed moon disc, atmospheric fog, and animated water with reflections and twilight glints
* **Particles & animation:** particle emitters/generators and flat-skeleton skeletal animation with sampled clips and joint bounds

### Simulation, Physics, Scripting, AI & Audio
* **Physics (Jolt):** rigid bodies, broadphase collision queries, character controller component, and play-mode physics tools for scenes that opt in (grab, drag, poke, spawn, grenades)
* **Scripting (Luau):** project-authorised fixed-step scene scripts, keyframed camera tracks/animators, and PostFX fade bindings
* **AI & navigation:** Recast/Detour navigation meshes, tiled navmesh caching, crowd simulation, and a GOAP planner
* **Audio & networking:** spatialized audio via SDL3_mixer (FLAC, Vorbis, FluidSynth) and OpenAL Soft backends; client/server networking over Boost.Asio

### Editor, Tooling & Core
* **Dockable Dear ImGui editor:** Divide Dark (default) and Divide Light themes following system appearance, Scene View play/pause toolbars, ImGuizmo transform gizmos, undo/redo, node preview, content/solution explorers, property inspector, PostFX editor, output console, and hot-reloading of assets and shaders
* **In-game UI & text:** CEGUI integration and FreeType / Fontstash SDF text rendering
* **Core architecture:** C++23, fixed simulation tick decoupled from rendering, multithreaded `TaskPool` and parallel asset loading, `FrameArena` scratch allocators, handle-based resource/object pools, content-hashed cooked asset caches (Basis Universal texture compression, meshoptimizer), optional mimalloc allocator and Optick profiling
* **Cross-platform & validation:** [CMake build presets](CMakePresets.json) for Windows (MSVC / Clang), Linux (GCC / Clang, X11 / Wayland), and macOS (`arm64` / `x86_64`), Project Manager launcher, Catch2 unit test suite, and automated smoke-test harness with camera tracks and frame comparison

## How to build & run

### Minimum CPU requirements
* **x86:** SSE4.2
* **ARM:** NEON

Presets request `AVX2` by default on x86. For older CPUs, configure with `-DDIVIDE_VECTOR_EXTENSION_SET=SSE42` (or `AVX` for an AVX-only target). Unsupported requested levels fail configuration before dependency installation. Jolt uses the selected dependency ISA; ARM uses NEON.

The engine's macOS `x86_64` presets default to `AVX` on Intel hosts. On Apple Silicon, the CMake Rosetta detector automatically overrides the engine request with `SSE42` and reports the override, including during dependency-free preflight. Jolt follows the same AVX/Intel and SSE4.2/Rosetta selection.

### All platforms
* Clone with recursive submodules (`git clone --recurse-submodules`), needed for `vcpkg`. If cloned without submodules, CMake attempts to initialize `vcpkg` automatically during configure, or you can run `git submodule update --init vcpkg`.
* Install **CMake 4.2 or newer**, **Ninja**, and a **C++23-capable compiler**. Check `cmake --version` in your build shell. If your IDE bundles CMake, check its selected version too. To match CI, use the [pinned CMake and Ninja versions](.github/actions/common-config/action.yml).

### Checkout layout

Run from the checkout root. Shared settings live in `Config/`. Normal runs save personal settings, editor layout,
screenshots and per-project scene saves in `UserData/`. Back up that ignored folder before discarding a worktree
or cleaning ignored files. You can regenerate `Output/` by rebuilding and running Divide.

Before switching an existing checkout, back up `SaveData/`, `Screenshots/`, `imgui.ini` and any local changes
or backups under `XML/` outside the checkout. Divide does not import them automatically. Copy the saves you
want to keep into `UserData/Saves/<Project>/<Scene>/`, and keep only personal overrides in `UserData/Config.xml`
and `UserData/Editor/Editor.xml`. The layout file is `UserData/Editor/ImGui.ini`. Old build and cache folders
stay ignored while branches switch layouts. Remove them once no branch needs them.

Run `node Tools/Validation/CheckAssetPaths.mjs` after staging changes to check tracked paths, asset references and local documentation links.

### Visual Studio Code
* Open the repository root in VS Code (with the CMake Tools and C++ extensions installed).
* Under the **CMake Project Status** view, select the desired Configure preset followed by the desired Build preset.
* Build and run as needed.
* Works on Windows, Linux, and macOS.

### Windows
* Divide uses [short intermediate names](https://cmake.org/cmake/help/latest/variable/CMAKE_INTERMEDIATE_DIR_STRATEGY.html) by default to keep object paths short in nested worktrees. Executable paths stay the same.
* Debug and RelWithDebInfo presets embed compiler debug information in object files (`/Z7`) to avoid long PDB paths; the linker still emits PDBs for debugging.
* Debug builds disable MSVC iterator debugging (`DIVIDE_DEBUG_ITERATORS=OFF`) and enable standard library hardening by default for faster multithreaded asset loading. To opt into `_ITERATOR_DEBUG_LEVEL=2`, use `windows-msvc-editor-instrumentation-iterator-debug` (or pass `-DDIVIDE_DEBUG_ITERATORS=ON`); it uses a separate vcpkg triplet, so its first configure rebuilds dependencies.
* **Visual Studio:** open the repository root in Visual Studio (with CMake tools installed), pick a preset from the Build Preset dropdown (e.g. `windows-msvc-debug-editor`, `windows-msvc-release-editor`, or the `windows-clang-*` equivalents), and build/run.
* **Command line (Developer PowerShell / Command Prompt with CMake and Ninja on `PATH`):**
  ```powershell
  cmake --preset windows-msvc-editor
  cmake --build --preset windows-msvc-debug-editor --target Divide-Project-Manager
  .\Output\Build\windows-msvc-editor\bin\Debug\Divide-Project-Manager.exe
  ```
* From PowerShell, use [`.\BUILD.bat` or `.\RUN.bat`](#project-manager-shortcuts). The build script locates the Visual Studio x64 C++ tools automatically.

### Linux
Install the [native packages used by Linux CI](.github/actions/build-tools/linux/action.yml). Run `./RUN.sh` from the repository root or build and start the Project Manager manually with GCC (or replace `gcc` with `clang` for Clang presets):

```sh
cmake --preset linux-gcc-editor
cmake --build --preset linux-gcc-debug-editor --target Divide-Project-Manager
./Output/Build/linux-gcc-editor/bin/Debug/Divide-Project-Manager
```

### macOS
Install the Xcode Command Line Tools and the Homebrew prerequisites used by macOS CI (`nasm`, `autoconf`, `autoconf-archive`, `automake`, `libtool`, `bison` with `brew link --force bison`; see [build setup](.github/actions/build-setup/macos/action.yml) and [CMake build](.github/actions/cmake-build/macos/action.yml)). Run `./RUN.sh` from the repository root on either architecture. For a manual build on Apple Silicon, use the commands below. On Intel Macs, replace `arm64` with `x86_64` in all three commands:

```sh
cmake --preset macos-clang-arm64-editor
cmake --build --preset macos-clang-arm64-debug-editor --target Divide-Project-Manager
./Output/Build/macos-clang-arm64-editor/bin/Debug/Divide-Project-Manager
```

### Project Manager shortcuts

| Action | Windows (PowerShell) | Linux and macOS |
|---|---|---|
| Build or update the Release editor and Project Manager | [`.\BUILD.bat`](BUILD.bat) | [`./BUILD.sh`](BUILD.sh) |
| Launch the Project Manager | [`.\RUN.bat`](RUN.bat) | [`./RUN.sh`](RUN.sh) |

Install the prerequisites above first. BUILD uses MSVC on Windows, GCC on Linux
and the current architecture's Clang preset on macOS. It configures the build
directory when needed, builds the requested configuration and prints the output
directory without launching anything. Run BUILD again after source changes.
Building `Divide-Project-Manager` also builds `Divide-Framework` in the same
configuration and places it beside the launcher.

RUN reuses a matching Project Manager and engine. With no option, `-R` or
`Release`, it prefers Release and falls back to an existing Debug pair. Linux
checks GCC then Clang for each configuration. If no suitable pair exists, RUN
calls BUILD first. Both commands accept `-D` or `Debug` to require Debug, and
`--help` for usage.

### Running unit tests
Internal Catch2 unit tests (`BUILD_TESTING_INTERNAL`) are enabled by default. Building `--target Divide-Project-Manager` alone does not build the test executables, so build `Divide-Test-Platform` and `Divide-Test-Engine` (or build the default target without `--target`) before running the matching test preset from the repository root:

```sh
# Windows (MSVC)
cmake --build --preset windows-msvc-debug-editor --target Divide-Test-Platform Divide-Test-Engine
ctest --preset test-windows-msvc-debug-editor

# Linux (GCC)
cmake --build --preset linux-gcc-debug-editor --target Divide-Test-Platform Divide-Test-Engine
ctest --preset test-linux-gcc-debug-editor

# macOS (arm64; replace arm64 with x86_64 on Intel Macs)
cmake --build --preset macos-clang-arm64-debug-editor --target Divide-Test-Platform Divide-Test-Engine
ctest --preset test-macos-clang-arm64-debug-editor
```

### Generating API documentation

CMake generates a Doxyfile in the build directory from [Tools/Doxygen/Doxyfile.in](https://github.com/IonutCava/Divide-Framework/blob/master/Tools/Doxygen/Doxyfile.in). To generate HTML on demand, install Doxygen before configuring and run `cmake --build <build-directory> --target docs`. That target locks `Output/Doxygen/html` for the run. Open `Output/Doxygen/html/index.html` to browse the result. Doxywizard can open the generated Doxyfile with the working directory set to the repository root, but only while the docs target is not running, because Doxywizard does not take that lock.

## Selecting a project and scene

The Project Manager starts with the editor's saved theme and UI scale. Use the sun,
moon or monitor in the title bar to select Light, Dark or System. The choice is
saved for both programs. System follows changes to the OS appearance.

Select a project, choose a scene tile, select **Editor** or **Game**, then click **Launch**. In a narrow window, switch between **Projects** and **Scenes** with the button below the toolbar.

The project list scrolls independently. **Duplicate** and **Delete** below it
require a selection, and the default project cannot be deleted.

The workspace button opens the checkout in VS Code when available. Otherwise it
uses the first detected editor or the system file manager. Use the arrow beside it to
rescan supported editors and choose one, or select **Open Folder**. If a supported editor
is missing, add its executable to your `PATH` and restart the Project Manager.

Bundled projects under `Projects/` include `Default`, `Feature Tests`, `Games` (e.g. `WarScene`), and `Rendering Experiments` (e.g. `TestPBR`, `TestGLTF`, `TestDecals`, `TestOIT`, `LocalEmitters`).

To change a launcher image, set `<Icon>icon.png</Icon>` inside `<config>` in the
[project configuration](Projects/Games/config.xml). The path is relative to the project folder.
For a scene, put `<Icon>preview.jpg</Icon>` alongside `<assets>` in its
[scene XML](Projects/Games/Scenes/WarScene.xml). The path is relative to the matching
[scene folder](Projects/Games/Scenes/WarScene/). Use a transparent PNG for a project
and a small landscape screenshot for a scene. Reopen the launcher to see changes.

To bypass the launcher, run the built engine from the repository root with explicit startup flags. For example, with the Windows Debug editor preset:

```powershell
.\Output\Build\windows-msvc-editor\bin\Debug\Divide-Framework.exe "--project=Games" "--scene=WarScene" --enableEditor
```

Replace the project and scene names with existing targets (`--scene` requires `--project`). Use `--disableEditor` for Game mode. Project and scene names must match exactly; an explicit missing selection fails instead of loading another target. These overrides apply only to that launch and do not replace saved startup settings. See [StartupLaunch.cpp](Source/Core/StartupLaunch.cpp) for project and scene selection rules.

## Third-Party Libraries & Credits

> If I accidentally breached any license, please open an issue and I will address it immediately.
> I did try to comply with all of them, but I may have missed something.

Vendored library revisions, licenses, overlay port patches, and legacy asset provenance are tracked in [Docs/Dependencies.md](Docs/Dependencies.md).

### Core, Containers, Threading & Memory
* **EASTL:** https://github.com/electronicarts/EASTL
* **{fmt}:** https://github.com/fmtlib/fmt
* **GLM:** https://github.com/g-truc/glm
* **EntityComponentSystem:** https://github.com/tobias-stein/EntityComponentSystem
* **moodycamel::ConcurrentQueue:** https://github.com/cameron314/concurrentqueue
* **skarupke flat_hash_map / bytell_hash_map:** https://github.com/skarupke/flat_hash_map
* **mimalloc:** https://github.com/microsoft/mimalloc
* **MemoryPool:** https://github.com/cacay/MemoryPool
* **CTRE (Compile Time Regular Expressions):** https://github.com/hanickadot/compile-time-regular-expressions
* **sse2neon:** https://github.com/DLTcollab/sse2neon
* **Boost** (`boost-asio` for networking; `boost-property-tree` in manifest): https://www.boost.org
* **SimpleFileWatcher:** https://github.com/jameswynn/simplefilewatcher
* **SimpleIni:** https://github.com/brofield/simpleini
* **pugixml:** https://github.com/zeux/pugixml
* **Expat** (XML parser for CEGUI): https://libexpat.github.io
* **Optick** (optional profiling): https://github.com/bombomby/optick
* **Catch2** (internal test builds only): https://github.com/catchorg/Catch2

### Windowing, Platform & Audio
* **SDL3:** https://github.com/libsdl-org/SDL
* **SDL3_image** (with `libjpeg` / `libpng`): https://github.com/libsdl-org/SDL_image
* **SDL3_mixer** (with **FluidSynth**, **libFLAC**, and **libvorbis**): https://github.com/libsdl-org/SDL_mixer
* **OpenAL Soft:** https://github.com/kcat/openal-soft
* **Wayland** (Linux): https://wayland.freedesktop.org

### Graphics & Shaders
* **OpenGL:**
  * **glbinding:** https://github.com/cginternals/glbinding
  * **GLIM (OpenGL Immediate Mode for OpenGL 3.0)** by Jan Krassnigg: https://community.khronos.org/t/glim-opengl-immediate-mode-for-opengl-3-0/56957
* **Vulkan:**
  * **Vulkan Headers / Loader:** https://github.com/KhronosGroup/Vulkan-Headers
  * **glslang:** https://github.com/KhronosGroup/glslang
  * **SPIRV-Reflect:** https://github.com/KhronosGroup/SPIRV-Reflect
  * **Vulkan Memory Allocator (VMA):** https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator
  * **vk-bootstrap:** https://github.com/charles-lunarg/vk-bootstrap
  * **Vulkan-Descriptor-Allocator:** https://github.com/vblanco20-1/Vulkan-Descriptor-Allocator
* **NVIDIA NRI:** https://github.com/NVIDIA-RTX/NRI
* **Frexx CPP (C Preprocessor / `fcpp`):** https://github.com/bagder/fcpp

### Physics, AI, Scripting & Procedural
* **Jolt Physics:** https://github.com/jrouwe/JoltPhysics
* **Luau:** https://luau.org
* **Recast & Detour (RecastNavigation):** https://github.com/recastnavigation/recastnavigation
* **LZ4** (navigation tile cache compression): https://github.com/lz4/lz4
* **cppGOAP** (Prylis Inc.): https://github.com/cpowell/cppGOAP
* **CurlNoise:** https://github.com/rajabala/CurlNoise
* **Tileable Volume Noise:** https://github.com/sebh/TileableVolumeNoise

### UI & Fonts
* **Dear ImGui:** https://github.com/ocornut/imgui
* **ImGuizmo:** https://github.com/CedricGuillemet/ImGuizmo
* **imgui_club** (`imgui_memory_editor`): https://github.com/ocornut/imgui_club
* **imgui-node-editor:** https://github.com/thedmd/imgui-node-editor
* **imguistyleserializer:** https://github.com/Flix01/imgui/tree/imgui_with_addons/addons/imguistyleserializer
* **IconFontCppHeaders:** https://github.com/juliettef/IconFontCppHeaders
* **CEGUI:** http://cegui.org.uk
* **FreeType:** https://freetype.org
* **fontstash** (with Bjoern Hoehrmann's UTF-8 decoder): https://github.com/memononen/fontstash

### Asset Import & Compression
* **Assimp (Open Asset Import Library):** https://github.com/assimp/assimp
* **Draco** (glTF mesh decompression in Assimp): https://github.com/google/draco
* **STB:** https://github.com/nothings/stb
* **fpng:** https://github.com/richgel999/fpng
* **meshoptimizer:** https://github.com/zeux/meshoptimizer
* **Basis Universal** (block compression & DDS reading): https://github.com/BinomialLLC/basis_universal
* **zlib:** https://zlib.net
* **libpng:** http://www.libpng.org
* **libjpeg:** https://libjpeg.sourceforge.net

### Adapted Source Modules & Build Scripts
* **Vulkan initializers:** Sascha Willems (`vkInitializers.h`) — https://github.com/SaschaWillems/Vulkan
* **Networking base:** OneLoneCoder (`olc::net` in `Source/Networking/Headers/Common.h`)
* **Navigation & crowd wrappers:** Jonas Hauquier (`DivideCrowd.h`, `DivideRecast.h`, `Character.h`) and Lethal Concept (`NavMesh.h`, `NavMeshLoader.h`)
* **Terrain tile ring:** NVIDIA Corporation (`Source/Environment/Terrain/TileRing.*`)
* **Clustered clip region:** Ola Olsson (`Source/Rendering/Headers/ClipRegion.h`)
* **ByteBuffer:** MaNGOS (`Source/Core/Headers/ByteBuffer.h`)
* **Math helpers:** Alexander Zaprjagaev, NoLimitsDesigns, and Google Closure Library (`Source/Core/Math/`)
* **CMake modules:** Matthias Kretz (`Vc` — `OptimizeForArchitecture.cmake`, `AddCompilerFlag.cmake`), Kitware / Alexander Neundorf (`CheckC/CXXCompilerFlag.cmake`), Martin Gräßlin (`FindWayland.cmake`)

### Third-Party Sample Assets & Fonts
* **Khronos glTF Sample Assets** (`Assets/Models/glTF-Sample-Assets/`, see per-model `LICENSE.md` files): https://github.com/KhronosGroup/glTF-Sample-Assets
* **Legacy character test assets:** *Bob* by Ken Beyer / KatsBits ([bob.source.txt](Assets/Models/bob.source.txt)) and *Dwarf* by Psionic Design ([dwarf-Read-Me.txt](Assets/Models/dwarf-Read-Me.txt))
* **Bundled fonts & icon sets** (`Assets/GUI/fonts/`, individual licenses included alongside each font): DejaVu, Droid, Open Sans, Ubuntu, ProggyClean (via Dear ImGui), Font Awesome, Fork Awesome, Kenney Icons, and Material Design Icons
