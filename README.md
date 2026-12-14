<!-- Copyright (c) 2026 DIVIDE-Studio -->
[![Windows Builds](https://github.com/IonutCava/Divide-Framework/actions/workflows/Windows.yml/badge.svg)](https://github.com/IonutCava/Divide-Framework/actions/workflows/Windows.yml)
[![Linux Builds](https://github.com/IonutCava/Divide-Framework/actions/workflows/Linux.yml/badge.svg)](https://github.com/IonutCava/Divide-Framework/actions/workflows/Linux.yml)
[![MacOS Builds](https://github.com/IonutCava/Divide-Framework/actions/workflows/MacOS.yml/badge.svg)](https://github.com/IonutCava/Divide-Framework/actions/workflows/MacOS.yml)

# Divide-Framework [![MIT Licensed](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

Website: [divide-studio.com](http://www.divide-studio.com)

ToDo List: [Trello.com/divide-todo](https://trello.com/b/mujYqtxR/divide-todo)

Twitter: [x.com/ionutcava](https://x.com/ionutcava)

## The How and the Why
Yup, YAGE. Yet Another Game Engine. A toy engine, mind you, never intended for general release or something people will ever require support with.
It is something I use to experiment on, learn new things, practice, prototype and eventually, try and ship a game or two with.

This code started during my first days in university. The first iteration looked like this: [Youtube link](https://www.youtube.com/watch?v=VWNjdmhz-lM).

Next to no programming experience and it shows in the parts of code that survived since then (all the SceneNode and Resource stuff). Started with a lot of OOP and "Clean Code" with C++98 and currently developed using as much DoD as possible (basic structs and enums, inheritance mostly for interfaces or restrictions {NonCopyable, NonMovable, etc}) but with C++23 for ease of use (constexpr and concepts over templates, threading and filesystem builtin, lambdas over function pointers etc).

It got me through learning old-school OpenGL (1.x, 2.x), core GL (3.x, 4.x) and some AZDO techniques (indirect rendering, bindless textures, persistently mapped buffers, etc).
Currently using it to learn Vulkan 1.4 (the minimum supported Vulkan version; why would I learn about framebuffers, subpasses and renderpasses now? Maybe for mobile, but I don't see myself doing that now, and if I did, I'd learn that as required).

The reason it's published on GitHub are:
* so I can store the code somewhere central and keep track of changes.
* if people do as I do and search for various things (functions, enums, etc) on GitHub, maybe my code can help.
* if anyone is struggling with solving a problem that I already banged my head against, feel free to get inspired by it.

If you plan to use any parts of this code in a commercial product, a couple of things:
* Are you sure?
* Please let me know as I'm curious to see where and why and also, I'd highly appreciate it.
  
## How to build & run
### Minimum CPU requirements:
- x86: SSE4.2
- ARM: NEON

Presets request AVX2 by default on x86. For older CPUs, configure with
`-DDIVIDE_VECTOR_EXTENSION_SET=SSE42` (or `AVX` for an AVX-only target).
Unsupported requested levels fail configuration before dependency installation.
Jolt uses the selected dependency ISA; ARM uses NEON.
The engine's macOS x86_64 presets default to AVX on Intel hosts. On Apple Silicon,
the CMake Rosetta detector automatically overrides the engine request with
SSE4.2 and reports the override, including during dependency-free preflight.
Jolt follows the same AVX/Intel and SSE4.2/Rosetta selection.

### All:
- Clone with recursive submodules (e.g. git clone --recurse-submodules). Needed for vcpkg.
- Install CMake >= 3.29.2, Ninja, and a C++23-capable compiler.
### Visual Studio Code:
- Open the root folder in VSCode (with CMake and C++ extensions installed).
- Under CMake Project Status view, select the desired Configure preset followed by the desired Build preset.
- Build and Run as needed.
- Works on both Windows and Linux.
### Windows:
- Debug and RelWithDebInfo presets embed compiler debug information in object files
  (`/Z7`) to avoid long compiler PDB paths. Objects and libraries may be larger;
  the linker can still produce PDBs for debugging.
- `windows-msvc-editor-instrumentation-no-iterator-debug` builds Debug without MSVC iterator debugging,
  for faster multithreaded asset loading. It uses its own vcpkg triplet, so its first configure builds every
  dependency again.
- Engine / Game builds:
   - Open the root folder in Visual Studio (with CMake tools installed).
   - Select the desired preset from the Build Preset dropdown.
   - Build and Run as needed.
- Project Manager:
   - Open the repository root in VS/VSCode and build the `Divide-Project-Manager` target.
   - This also builds `Divide-Framework` in the same configuration and places it beside the launcher.
   - Alternatively, `RUN.bat` launches the Release manager from `out\build\windows-msvc-editor\bin\Release`, falling back to an existing Debug build. Use `RUN.bat -D` (or `Debug`) to select Debug explicitly.
   - If no suitable executable exists, the script configures `windows-msvc-editor` and builds the manager with the matching build preset. This requires a developer command prompt with CMake and Ninja on `PATH`.
   - The manager includes a separate button to open the framework workspace in VS Code when detected.

### Linux:
Install the [native packages used by Linux CI](.github/actions/build-tools/linux/action.yml). From the repository root, build and start the Project Manager with GCC.

```sh
cmake --preset linux-gcc-editor
cmake --build --preset linux-gcc-debug-editor --target Divide-Project-Manager
./out/build/linux-gcc-editor/bin/Debug/Divide-Project-Manager
```

### macOS:
Install the Xcode Command Line Tools and the [build tools](.github/actions/build-setup/macos/action.yml) and [vcpkg prerequisites](.github/actions/cmake-build/macos/action.yml) used by macOS CI. Run these commands from the repository root on Apple Silicon. On Intel Macs, replace `arm64` with `x86_64` in all three commands.

```sh
cmake --preset macos-clang-arm64-editor
cmake --build --preset macos-clang-arm64-debug-editor --target Divide-Project-Manager
./out/build/macos-clang-arm64-editor/bin/Debug/Divide-Project-Manager
```

## Selecting a project and scene

In the Project Manager, select a project in the left column, choose a scene tile on the right, select **Editor** or **Game**, then click **Launch**. The project list scrolls independently; **Duplicate** and **Delete** below it require a selection, and the default project cannot be deleted. **Open VS Code** opens the framework workspace without launching a scene; when VS Code is not detected, the disabled button explains why in its tooltip.

To bypass the launcher, run the built engine from the repository root with explicit startup flags. For example, with the Windows Debug editor preset:

```powershell
.\out\build\windows-msvc-editor\bin\Debug\Divide-Framework.exe "--project=<project-name>" "--scene=<scene-name>" --enableEditor
```

Replace the placeholders with existing project and scene names. Use `--disableEditor` for Game mode. Project and scene names must match exactly; an explicit missing selection fails instead of loading another target. These overrides apply only to that launch and do not replace saved startup settings. See [StartupLaunch.cpp](Source/Core/StartupLaunch.cpp) for project and scene selection rules.

## Features:

* OpenGL 4.6 (AZDO) renderer

* Experimental Vulkan renderer

* C++23

* [CMake build presets](CMakePresets.json) for Windows, Linux and macOS.

## Screenshots
Framework Screenshot
![Framework Screenshot](http://divide-studio.co.uk/Editor.png)  

Scene Manipulation Screenshot
![Scene Manipulation Screenshot](http://divide-studio.co.uk/Editor2.png)  

Vulkan Rendering Backend
![Vulkan Rendering Backend](http://divide-studio.co.uk/VulkanRenderer.png)  

Day night cycle
![Day night cycle](http://divide-studio.co.uk/fun2.png)  

Editor Grid
![Editor_Grid](http://divide-studio.co.uk/EditorGrid.png)  

PBR Materials
![PBR](http://divide-studio.co.uk/pbr.png)  

PBR Materials at night
![PBR](http://divide-studio.co.uk/pbr2.png)  

Sponza rendering  
![Sponza rendering](http://divide-studio.co.uk/Rendering.png)  

ImGUI Docking  
![ImGUI Docking](http://divide-studio.co.uk/Windows.png)  

SSR  
![SSR](http://divide-studio.co.uk/SSR.png)  

Grass/Sky/Fog  
![Grass/Sky/Fog](http://divide-studio.co.uk/sky_fog_2.png)  

God Rays  
![GodRays](http://divide-studio.co.uk/god-rays-canopy.jpg)  

Physically Based Bloom:
![Bloom](http://divide-studio.co.uk/Bloom.png)  

# Third Party libs:
```
If I accidentally breached any license, please open an issue and I will address it immediately.
I did try to comply with all of them, but I may have missed something.
```

Vendored library revisions, licenses, and local patches are listed in
[docs/dependencies.md](docs/dependencies.md).

* EASTL: https://github.com/electronicarts/EASTL
* SDL: https://github.com/libsdl-org
* {fmt}: https://github.com/fmtlib/fmt
* ECS: https://github.com/tobias-stein/EntityComponentSystem
* JoltPhysics: https://github.com/jrouwe/JoltPhysics
* Luau: https://luau.org
* Optick: https://github.com/bombomby/optick
* ReCast: https://github.com/recastnavigation/recastnavigation
* UI
    * CEGUI: http://cegui.org.uk
    * Dear ImGui: https://github.com/ocornut/imgui
    * ImGuizmo: https://github.com/CedricGuillemet/ImGuizmo
    * imgui_club: https://github.com/ocornut/imgui_club
    * ImGuiAl: https://github.com/leiradel/ImGuiAl
    * imguifilesystem: https://github.com/Flix01/imgui/tree/imgui_with_addons/addons/imguifilesystem
    * imguistyleserializer: https://github.com/Flix01/imgui/tree/imgui_with_addons/addons/imguistyleserializer
    * Node Editor in ImGui: https://github.com/thedmd/imgui-node-editor
    * fontstash: https://github.com/memononen/fontstash
    * IconFontCppHeaders: https://github.com/juliettef/IconFontCppHeaders
* Asset Management:
    * Open-Asset-Importer-Library: https://github.com/assimp/assimp
    * Draco (glTF mesh decompression in Assimp): https://github.com/google/draco
    * STB: https://github.com/nothings/stb
    * meshoptimizer: https://github.com/zeux/meshoptimizer
    * Basis Universal (block compression and DDS reading): https://github.com/BinomialLLC/basis_universal
    * Frexx CPP (C Preprocessor): https://github.com/bagder/fcpp
* OpenAL-soft: https://github.com/kcat/openal-soft
* OpenGL:
    * glbinding: https://github.com/cginternals/glbinding
    * OpenGL Immediate Mode for OpenGL 3.0: https://community.khronos.org/t/glim-opengl-immediate-mode-for-opengl-3-0/56957
* Vulkan:
    * glslang: https://github.com/KhronosGroup/glslang
    * SPIRV-Reflect: https://github.com/KhronosGroup/SPIRV-Reflect
    * VMA: https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator
    * vk-bootstrap: https://github.com/charles-lunarg/vk-bootstrap
    * Vulkan-Descriptor-Allocator: https://github.com/vblanco20-1/Vulkan-Descriptor-Allocator
* NRI: https://github.com/NVIDIA-RTX/NRI
* Memory Management:
    * Fixed Block Allocator: https://www.codeproject.com/Articles/1083210/An-efficient-Cplusplus-fixed-block-memory-allocato
    * Arena Allocator: https://www.codeproject.com/Articles/44850/Arena-Allocator-DTOR-and-Embedded-Preallocated-Buf
    * Memory Pool: https://github.com/cacay/MemoryPool
* moodycamel::ConcurrentQueue: https://github.com/cameron314/concurrentqueue
* Boost (for ASIO and faster regex + 3rd party libs) : https://www.boost.org
* cppGOAP: https://github.com/cpowell/cppGOAP
* CurlNoise: https://github.com/rajabala/CurlNoise
* Tileable Volume Noise: https://github.com/sebh/TileableVolumeNoise/
* simplefilewatcher: https://code.google.com/archive/p/simplefilewatcher/
* simpleini: https://github.com/brofield/simpleini
* GLM: https://github.com/g-truc/glm
* skarupke hash maps: https://github.com/skarupke
* Catch2 (internal test builds only): https://github.com/catchorg/Catch2
* various 3rd party parser libs:
    * freetype: https://freetype.org
    * freeimage: https://freeimage.sourceforge.io
    * libjpeg: https://libjpeg.sourceforge.net
    * libpng:http://www.libpng.org
    * zlib: https://zlib.net
