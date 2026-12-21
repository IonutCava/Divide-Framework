# Third-party dependencies

<!-- Copyright (c) 2026 DIVIDE-Studio -->

`vcpkg.json` manages most dependencies. Some larger dependencies are fetched
through CMake. Small libraries may be vendored in `Source/ThirdParty` when
their licenses permit it.

## Vendored library provenance

The following libraries are copied from the listed upstream revisions instead
of being fetched at configure time. Paths are relative to each library's
folder in `Source/ThirdParty`, except where the folder is `.`. Build wiring is
in `Source/ThirdParty/CMakeHelpers/ImportPackages.cmake`.

When updating a library, copy the required upstream files, preserve their
license notices, reapply any compatibility patches, and update the revision
below.

| Library / folder | Upstream | Commit | License | Files |
|---|---|---|---|---|
| `flat_hash_map` | https://github.com/skarupke/flat_hash_map | `2c4687431f978f02a3780e24b8b701d22aa32d9c` | BSL-1.0 (`LICENSE_1_0.txt`) | `bytell_hash_map.hpp`, `flat_hash_map.hpp` |
| `MemoryPool` | https://github.com/cacay/MemoryPool | `1ab4683e38f24940afb397b06a2d86814d898e63` | MIT (file headers) | `StackAlloc.h`, `C-11/MemoryPool.h`, `C-11/MemoryPool.tcc` |
| `TileableVolumeNoise` | https://github.com/IonutCava/TileableVolumeNoise | `9572fe4ea32dd5ebf7d311cb6a5376a5215613c0` | MIT (`LICENSE.md`) | `TileableVolumeNoise.h/.cpp` |
| `CurlNoise` | https://github.com/IonutCava/CurlNoise (fork of rajabala/CurlNoise) | `b8baf020c8d2b449e56ccc5b6a3c7ee6890f9453` | zlib (`LICENSE`); `vmath.hpp` BSD-3-Clause (header) | `CurlNoise/Curl.h/.cpp`, `CurlNoise/Noise.h/.cpp`, `CurlNoise/vmath.hpp` |
| `SimpleFileWatcher` | https://github.com/jameswynn/simplefilewatcher | `4bccd086621698f21a6e95f3ff77c559f862184a` | MIT (`License.txt`) | `include/FileWatcher/*.h`, `source/*.cpp` |
| `fcpp` | https://github.com/IonutCava/fcpp | `f25c3bfc38fa5bef669a0845edeba0882fc81ecb` | BSD-3-Clause (`COPYING`), MIT notices in sources | `cpp1-6.c`, headers, `README` |
| `imgui_club` | https://github.com/ocornut/imgui_club | `da32fb90bfb7e5b2a687b972105cc3b6d3db0321` | MIT (`LICENSE.txt`) | `imgui_memory_editor/imgui_memory_editor.h` |
| `IconFontCppHeaders` | https://github.com/juliettef/IconFontCppHeaders | `8886c5657bac22b8fee34354871e3ade2a596433` | zlib (`licence.txt`) | `IconsForkAwesome.h` |
| SimpleIni (`.`) | https://github.com/brofield/simpleini | `877f7357d1fa4232f1f3352e5028f99899210b27` (`v4.26`) | MIT (`LICENCE.txt`) | `SimpleIni.h` |
| `concurrentqueue` | https://github.com/cameron314/concurrentqueue | `9afb99746f0f5fc94ac8aef737053ae0481ba8d1` (`v1.0.5`) | BSD-2-Clause or BSL-1.0 (`LICENSE.md`) | `moodycamel/{concurrentqueue,blockingconcurrentqueue,lightweightsemaphore}.h` and internal debug header |
| CTRE (`.`) | https://github.com/hanickadot/compile-time-regular-expressions | `4ab18abfd88ccfc867734bf5d31b13285854577e` (`v3.11.0`) | Apache-2.0 (`CTRE-LICENSE`) | Complete upstream `include/` tree |
| `ImGuizmo` | https://github.com/CedricGuillemet/ImGuizmo | `b796ac3b861afc6e91ca74e4611effd9c9527367` (`1.10`) | MIT (`LICENSE`) | `ImGuizmo.cpp`, `ImGuizmo.h` |
| `sse2neon` | https://github.com/DLTcollab/sse2neon | `92f6de174717aef09033ad21568d5bb9e5470404` (`v1.9.1`) | MIT (`LICENSE`) | `sse2neon.h` |
| `imgui-node-editor` | https://github.com/thedmd/imgui-node-editor | `c24a8a80484568ce85bd92cfcb5c24646b951ac4` (`v0.9.3`) | MIT (`LICENSE`) | Four implementation files and their headers |

When updating SimpleFileWatcher, retain the [Linux destructor fix](../Source/ThirdParty/SimpleFileWatcher/source/FileWatcherLinux.cpp)
that closes the inotify descriptor when a directory watcher shuts down.

## Patched vcpkg ports

Overlay ports in `Source/CMakeHelpers/OverlayPorts/` replace the upstream vcpkg
ports. Reapply their patches when updating the pinned version.

Assimp 6.0.5 carries two glTF fixes for `KHR_materials_specular`.
`validate-sparse-texture-slots.patch` lets Debug validation accept the empty
specular texture slot 0 that glTF import leaves when only the colour texture is
set. `gltf-specular-keep-zero-factor.patch` keeps the extension when its
`specularFactor` is 0 and its colour is white.

The imgui-node-editor sources retain the `fix-vec2-math-operators`,
`remove-getkeyindex`, and `fix-imgui-v1.92.5` patches from the pinned vcpkg port.
They also include `<exception>` for `std::terminate` and adapt draw calls to
ImGui 1.92.8's parameter order and closed-path flag.

## Pinned vcpkg versions

`overrides` in `vcpkg.json` pin a port to a newer version than the registry
baseline in `vcpkg-configuration.json` provides. Remove an override once a
baseline update reaches that version.

`sdl3-mixer` is pinned to 3.2.6, the first release that locks each track while
mixing it ([SDL_mixer#869](https://github.com/libsdl-org/SDL_mixer/issues/869)).
3.2.4 read a track's format and spatialisation without that lock while other
threads changed them.

## Legacy character assets

- [Bob](../Assets/Models/bob.source.txt) by Ken Beyer (kat), © 2009 KatsBits.
  The mesh, animation and `guard1_*.png` textures match the
  [Assimp sample](https://github.com/assimp/assimp/tree/d53fbb91bcaba0f11bb2fed98bd48209c5505ea4/test/models-nonbsd/MD5).
  Divide includes modified versions of `iron_grill.png` and `round_grill.png`.
- [Dwarf](../Assets/Models/dwarf-Read-Me.txt) by Psionic Design, © 2004.
  Compared with the [Irrlicht sample](https://github.com/zaki/irrlicht/blob/97472da9c22ae4a49dfcefb9da5156601fa6a82a/media/dwarf-Read-Me.txt),
  `dwarf.x` has different material data and two additional animation sets.
  The mesh geometry and `dwarf.jpg` match.

## WarScene trees

The trees of the [main terrain](../Assets/Terrain/main/descriptor.xml) come from three
packs by LOLIPOP ([lolipop_1707](https://sketchfab.com/lolipop_1707)), each licensed under
[CC BY 4.0](http://creativecommons.org/licenses/by/4.0/). Each folder keeps the pack's
licence text.

- [Oak](../Assets/Models/Trees/Oak/license.txt): this work is based on
  ["Oak trees pack (17var, LODs, seasons, gameready)"](https://sketchfab.com/3d-models/oak-trees-pack-17var-lods-seasons-gameready-a5e4e64f9f1d4089bdcc6170a9333393).
- [Birch](../Assets/Models/Trees/Birch/license.txt): this work is based on
  ["Five Birch trees pack (lowpoly, LODs)"](https://sketchfab.com/3d-models/five-birch-trees-pack-lowpoly-lods-08fe5117138e4fdaa7ca440ef1201e07).
- [Maple](../Assets/Models/Trees/Maple/license.txt): this work is based on
  ["Maple trees pack (lowpoly, game ready, LODs)"](https://sketchfab.com/3d-models/maple-trees-pack-lowpoly-game-ready-lods-b5d2833c258f4054a01ee2b4ef85adf0).

Changes from the packs: each glTF holds one level of detail of one summer tree, with the
node transforms applied to the vertices, the second UV set removed and the leaf material
alpha-tested. The other variants, seasons, billboards and reference props are left out.
Textures are downscaled to 2048 pixels for leaves and 1024 pixels for bark, and maps
without an alpha channel are stored as JPEG. The leaves in the birch leaf texture are
darkened to two thirds and desaturated by a fifth, in linear light, so they sit with the
oak and maple leaves. The bark and twigs in the same texture are unchanged.
