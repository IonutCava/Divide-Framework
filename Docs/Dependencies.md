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

SimpleFileWatcher has these local changes. Retain them when updating it. The
[watcher tests](../Source/UnitTests/Test-Platform/FileWatcherTests.cpp) cover the last three.

- [Linux](../Source/ThirdParty/SimpleFileWatcher/source/FileWatcherLinux.cpp): the destructor closes the inotify descriptor.
- Linux: events of a removed watch are skipped, and a listener can remove its own watch.
- [Windows](../Source/ThirdParty/SimpleFileWatcher/source/FileWatcherWin32.cpp): a watch is freed only after its last callback has
  run, also when a listener or another watcher removes it. An assert checks that this happens on the thread that added it.
- Windows: a watch goes on after more changes than its buffer holds and reports them through the new
  `FileWatchListener::handleMissedChanges` in [FileWatcher.h](../Source/ThirdParty/SimpleFileWatcher/include/FileWatcher/FileWatcher.h).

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

## Project icons

The following project icons are unmodified 3D PNGs from
[Microsoft Fluent Emoji](https://github.com/microsoft/fluentui-emoji/tree/1ffb34c752ecf5d402f04cfb4b392c77f57c54bc/assets)
under the [MIT licence](../Projects/FluentEmoji-LICENSE.txt). Include the notice when redistributing them.

| Project | Upstream file |
|---|---|
| [Feature Tests](../Projects/Feature%20Tests/icon.png) | `Test tube/3D/test_tube_3d.png` |
| [Games](../Projects/Games/icon.png) | `Video game/3D/video_game_3d.png` |
| [Rendering Experiments](../Projects/Rendering%20Experiments/icon.png) | `Artist palette/3D/artist_palette_3d.png` |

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
Leaf textures are downscaled to 2048 pixels, and maps without an alpha channel are stored
as JPEG. The leaves in the birch leaf texture are darkened to two thirds and desaturated
by a fifth, in linear light, so they sit with the oak and maple leaves. The bark and twigs
in the same texture are unchanged. The oak and maple leaves are drawn towards one leaf green
at the same brightness, which removes their emerald and yellow outliers.

The young maple, the young oak and the bush of the terrain's undergrowth come from the same oak and maple packs. The bush
is ten copies of the oak pack's saplings grouped into one mesh, with the trunks cut below the leaves and the leaf cards
enlarged.

The slim forest trees (`maple_medium_02`, `maple_medium_03`, `maple_small_01` and `oak_medium_03`) come from the same
packs. Their leaf cards are the packs' second level of detail. Their bark is rebuilt with fewer sides from the first.
Branches and leaf cards are moved towards the trunk to narrow the crowns, and bare branch ends are cut. On the three
medium trees the lowest branches are moved up the trunk and short dead snags are added.

The packs' bark textures are replaced by maps made from these scans, all
[CC0](https://creativecommons.org/publicdomain/zero/1.0/):

| Maps | Scan | Author |
|---|---|---|
| `oak_bark` | [Bark 001](https://ambientcg.com/view?id=Bark001) | ambientCG |
| `maple_bark` | [Bark Willow 02](https://polyhaven.com/a/bark_willow_02) | Charlotte Baglioni (Poly Haven) |
| `birch_bark` | [Birch Bark 01](https://www.cgbookcase.com/textures/birch-bark-01) | cgbookcase |
| `birch_foot` | Birch Bark 01 and Bark 001, blended | cgbookcase, ambientCG |

Each set is 1024 pixels square, with OpenGL normals and with occlusion in red, roughness
in green and no metalness in blue. The 1:2 scans are joined with a mirrored copy of
themselves to fill the square. The materials darken the birch bark to half and the oak bark
to four fifths, so sunlit trunks do not look white. `birch_foot` wraps the lowest two metres of a birch: rough
dark bark at the ground that breaks up into the white bark above.

On the meshes, the bark UVs are rescaled to the scans' proportions and turned so the scans
stand upright, and the bark tangents are rebuilt for OpenGL normals. The trunks have a
root flare that runs on under the ground. The birch's two lowest trunk sections moved from
the leaf material to one of their own.

The oaks with ivy (`*_ivy.gltf`) share the bare oaks' geometry and add ivy of our own, grown over the bark. Its `ivy_*`
maps are composed from two [CC0](https://creativecommons.org/publicdomain/zero/1.0/) ambientCG leaf scans,
[Leaf Set 017](https://ambientcg.com/a/LeafSet017) and [Leaf Set 029](https://ambientcg.com/a/LeafSet029): the leaves are
darkened and layered into seven clusters. The stems beside them are generated.

## WarScene rocks and fallen wood

The rocks and `fallen_log_01` in `Assets/Models/Undergrowth/` are made from three Poly Haven models, all
[CC0](https://polyhaven.com/license):

| Models | Source | Authors |
|---|---|---|
| `rock_boulder_01`, `rock_boulder_02`, `rock_stones_01` | [Rock Moss Set 02](https://polyhaven.com/a/rock_moss_set_02) | Kless Gyzen |
| `fallen_log_01`, trunk | [Dead Tree Trunk 02](https://polyhaven.com/a/dead_tree_trunk_02) | Jenelle van Heerden, Rico Cilliers |
| `fallen_log_01`, branches | [Dry Branches Medium 01](https://polyhaven.com/a/dry_branches_medium_01) | Rico Cilliers |

The meshes are simplified to between 700 and 1,800 triangles and stand on the ground. The stones are three rocks of the
set scaled down and grouped, and the branches are scaled up and laid around the trunk. The textures are the sources' 1k
maps with OpenGL normals. The rocks ship no occlusion map, so theirs is full.

## Forest shrubs, dead wood and lake reeds

These models in `Assets/Models/Undergrowth/` are all [CC0](https://creativecommons.org/publicdomain/zero/1.0/):

| Models | Source | Authors |
|---|---|---|
| `elder_shrub_01`, `hawthorn_shrub_01`, `laurel_shrub_01` | [Bushes](https://opengameart.org/content/bushes) | Yughues (Nobiax) |
| `nettle_clump_01` | [Nettle Plant](https://polyhaven.com/a/nettle_plant) | Rob Tuytel, Rico Cilliers |
| `tree_stump_mossy_01` | [Treestump - Photogrammetry](https://opengameart.org/content/treestump-photogrammetry) | TinyWorlds |
| `tree_stump_01` | [Tree Stump 01](https://polyhaven.com/a/tree_stump_01) | Rob Tuytel |
| `fallen_log_02` | [Dead Tree Trunk](https://polyhaven.com/a/dead_tree_trunk) | Rob Tuytel |
| `fallen_branch_01` | [Dry Branches Medium 01](https://polyhaven.com/a/dry_branches_medium_01) | Rico Cilliers |
| `reed_stand_01`, `reed_stand_02`, `sedge_tufts_01` | [Foliage 001](https://ambientcg.com/a/Foliage001), [Foliage 002](https://ambientcg.com/a/Foliage002) | ambientCG |
| `hazel_shrub_01`, `hazel_thicket_01` | [Vegetation base texture pack](https://opengameart.org/content/paramecijs-vegetation-base-texture-pack), [Leaf Set 005](https://ambientcg.com/a/LeafSet005), [Leaf Set 014](https://ambientcg.com/a/LeafSet014) | para (paramecij), ambientCG |
| `ivy_carpet_01` | [Leaf Set 017](https://ambientcg.com/a/LeafSet017), [Leaf Set 029](https://ambientcg.com/a/LeafSet029), [Tiny weeds 3](https://opengameart.org/content/tiny-weeds-3) | ambientCG, Yughues (Nobiax) |
| `bramble_mound_01`, `fern_crown_01` | [Vegetation base texture pack](https://opengameart.org/content/paramecijs-vegetation-base-texture-pack) | para (paramecij) |

The shrubs are scaled to metres and named by their look. Their roughness is made from the specular maps, and the
laurel's flowers are removed. The nettles, stump, log and branch are simplified, the soil round `tree_stump_01` is cut
down, `fallen_log_02` is lightened, and `tree_stump_mossy_01` is scaled, darkened and desaturated. The leaves of the
shrubs and nettles are recoloured in linear light to the brightness and the green of the ferns and oak leaves around
them. The reeds and sedge share one atlas of straightened, darkened blades and seed heads, which a script
arranges into plants and stands.

A script also assembles the hazel, ivy, bramble and fern from leaf photographs and scans. The hazel's sprays combine two
twig photographs with single leaves. The ivy's mats are leaf scans laid over the ivy sheet of Tiny weeds 3. The bramble's
leaves are strawberry leaves narrowed and set in threes and fives. The fern has two whole fronds with slightly widened
leaflets. Baked light and shade are evened out, and every leaf is recoloured in linear light to one mean green. The
normal and roughness maps are made from the photographs, and the stem and cane bark is generated.

## Grass card textures

- `Assets/MiscImages/grass_knee_{dense,tall,short,mixed}.png` are composed from the
  [Grass Medium 02](https://polyhaven.com/a/grass_medium_02) blade atlas by Rico Cilliers (Poly Haven,
  [CC0](https://polyhaven.com/license)): its 1k diffuse, dry diffuse and alpha maps. The cards are for knee-height
  grass, drawn three to three and a half times as wide as they are high. Blades were cut out, tinted and arranged
  into clumps of 275 to 560 on a canvas of each card's drawn shape, 512 texels high. Blade tips follow an uneven
  skyline that falls towards the card's ends. Each canvas was narrowed to 1024x512 with alpha-weighted colour, and
  alpha was scaled so as many texels pass the alpha test as before. The blades were then darkened towards the root
  and to two thirds of their brightness in linear light, and their colour was spread into transparent texels.
  Their green was drawn towards that of the tree leaves. Last, the alpha was cut at the foot so neighbouring blades start at uneven heights: up to 15 percent of the card's
  height, and up to 25 percent at its ends.
- `Assets/MiscImages/grass_knee_*_normal.png` and `grass_knee_*_orm.png` place the same blades from that
  atlas's 1k OpenGL normal, roughness and ambient occlusion maps. The normals follow each blade's mirror and
  lean. The packed maps hold occlusion in red, roughness in green and no metalness in blue.
- `Assets/MiscImages/meadow_clutter_{yellow,pale,weeds,dry}.png` and their `_normal.png` and `_orm.png` maps are
  composed the same way, each on a canvas of its own drawn shape (2.4 to 3.6 times as wide as high), from the 1k
  diffuse, alpha or opacity, OpenGL normal, roughness and ambient occlusion maps of these Poly Haven atlases, all
  [CC0](https://polyhaven.com/license). Shrub Sorrel 01 ships no occlusion map, so
  its pieces use full occlusion. Flower heads were desaturated and lightened, leaves tinted, the dead leaves and
  blades browned, and the stalks drawn in. The grass blades in them are darkened as on the grass cards.

  | Card | Atlas | Authors | Pieces used |
  |---|---|---|---|
  | `yellow` | [Dandelion 01](https://polyhaven.com/a/dandelion_01) | Rob Tuytel, Rico Cilliers | Flower heads, leaves |
  | `yellow` | [Celandine 01](https://polyhaven.com/a/celandine_01) | Rob Tuytel, Rico Cilliers | Flower heads, leaves |
  | `pale`, `dry` | [Periwinkle Plant](https://polyhaven.com/a/periwinkle_plant) | Amal Kumar | Flower heads, yellowed leaves |
  | `pale`, `weeds` | [Shrub Sorrel 01](https://polyhaven.com/a/shrub_sorrel_01) | Rico Cilliers | Petals, trefoil leaves |
  | `weeds`, `dry` | [Weed Plant 02](https://polyhaven.com/a/weed_plant_02) | Rob Tuytel, Rico Cilliers | Broad leaves, dead leaf |
  | all | [Grass Medium 02](https://polyhaven.com/a/grass_medium_02) | Rico Cilliers | Green and dry blades |
- `Assets/MiscImages/forest_floor_{fern,litter}.png` and their `_normal.png` and `_orm.png` maps are composed the
  same way, on 1024x512 canvases, from the 1k diffuse, alpha or opacity, OpenGL normal, roughness and ambient
  occlusion maps of these Poly Haven atlases, all [CC0](https://polyhaven.com/license). The fern fronds were bent
  into arches and fanned out from three crowns. The leaves were cut out with an ellipse each and recoloured to browns
  and greyed ochres from their own shading. The litter card is seen from above, because it lies flat: its leaves,
  browned fronds and moss lie in a pile that thins out to a ragged edge, each darker the deeper it lies. The sticks
  are drawn. The fern card is darkened as the grass cards are, so the floor in the trees' shade reads no brighter than
  the meadow. On the litter card the moss and fronds were too, and then the whole card was greyed and darkened to the
  brown of the forest floor under it. Its roughness `r` is raised to `0.5 + 0.5 * r`, so lamps at a low angle do not
  make it glint.

  | Card | Atlas | Authors | Pieces used |
  |---|---|---|---|
  | `fern`, `litter` | [Fern 02](https://polyhaven.com/a/fern_02) | Rob Tuytel, Rico Cilliers | Fronds, green and browned |
  | `fern`, `litter` | [Moss 01](https://polyhaven.com/a/moss_01) | Rob Tuytel | Moss sprigs |
  | `fern`, `litter` | [Tree Small 02](https://polyhaven.com/a/tree_small_02) | Rico Cilliers | Leaves, browned |
  | `litter` | [Weed Plant 02](https://polyhaven.com/a/weed_plant_02) | Rob Tuytel, Rico Cilliers | Dead leaf |
  | `litter` | [Periwinkle Plant](https://polyhaven.com/a/periwinkle_plant) | Amal Kumar | Yellowed leaves, browned |
  | `fern` | [Grass Medium 02](https://polyhaven.com/a/grass_medium_02) | Rico Cilliers | Green blades |
- `Assets/MiscImages/forest_floor_{sorrel,moss}.png` and their `_normal.png` and `_orm.png` maps are composed the same
  way from [Shrub Sorrel 01](https://polyhaven.com/a/shrub_sorrel_01) by Rico Cilliers and [Moss
  01](https://polyhaven.com/a/moss_01) by Rob Tuytel, both [CC0](https://polyhaven.com/license), with the stalks drawn
  in. The moss lies flat, is recoloured towards the green of the ferns and is broken into ragged pieces by noise.
  The greens of the fern, sorrel and moss cards are then drawn towards the tree leaves' green at the same brightness.

## Moss on trees and rocks

- `Assets/MiscImages/moss.png` and `moss_surface.png` are made from
  [Moss003](https://ambientcg.com/view?id=Moss003) (ambientCG,
  [CC0](https://docs.ambientcg.com/license/)). The colour is desaturated and warmed, with the height in alpha. The
  surface map holds the OpenGL normal in red and green and the roughness in blue.

## Ground decals

The `forest_*` decals in `Assets/Decals` are made from scans released under CC0 by
[ambientCG](https://docs.ambientcg.com/license/) and [Poly Haven](https://polyhaven.com/license).

| Decal | Source |
|---|---|
| `forest_leaf_skirt`, `forest_leaf_pile` | [Leaf Set 012](https://ambientcg.com/a/LeafSet012), [Leaf Set 028](https://ambientcg.com/a/LeafSet028) and [Leaf Set 030](https://ambientcg.com/a/LeafSet030) (ambientCG), scattered leaf by leaf |
| `forest_road_edge` | [Rocky Trail](https://polyhaven.com/a/rocky_trail) by Amal Kumar (Poly Haven), cut to loose stones and greyed |
| `forest_twigs` | [Dry Branches Medium 01](https://polyhaven.com/a/dry_branches_medium_01) by Rico Cilliers (Poly Haven), seen from above |

## Greybox terrain textures

- `Assets/Terrain/climates_{05k,1k,4k}/greybox_paving/` is placeholder paving for WarScene's building pad and road,
  made from [Concrete Floor 02](https://polyhaven.com/a/concrete_floor_02) by Rob Tuytel (Poly Haven,
  [CC0](https://polyhaven.com/license)): its 4k diffuse, roughness, OpenGL normal and displacement maps. The diffuse
  was reduced to its luminance, lowered in contrast and set to a neutral grey, with roughness in alpha. The 1k and
  0.5k sets are scaled down from 4k. The 4k albedo is the 1k one scaled back up.

## Terrain ground textures

The `std_*` layers in `Assets/Terrain/climates_{05k,1k,4k}` are made from scans released under CC0
by [Poly Haven](https://polyhaven.com/license) and [ambientCG](https://docs.ambientcg.com/license/).

| Layer | Source |
|---|---|
| `std_grass_steep` | [Forest Ground 01](https://polyhaven.com/a/forrest_ground_01) by Rob Tuytel (Poly Haven) |
| `std_grass` | [Ground037](https://ambientcg.com/view?id=Ground037) (ambientCG) |
| `std_grass_lush` | [Grass004](https://ambientcg.com/view?id=Grass004) (ambientCG) |
| `std_cliffs` | [Rock051](https://ambientcg.com/view?id=Rock051) (ambientCG) |
| `std_cliffs_steep` | [Marble Cliff 05](https://polyhaven.com/a/marble_cliff_05) by Amal Kumar (Poly Haven) |
| `std_cliffs_grey` | [Rock058](https://ambientcg.com/view?id=Rock058) (ambientCG) |
| `std_pebbles` | [Ganges River Pebbles](https://polyhaven.com/a/ganges_river_pebbles) by Amal Kumar (Poly Haven) |
| `std_sand_yellow` | [Ground080](https://ambientcg.com/view?id=Ground080) (ambientCG) |
| `std_mud` | [Brown Mud Dry](https://polyhaven.com/a/brown_mud_dry) by Rob Tuytel (Poly Haven) |
| `std_forest_floor` | [Mud Forest](https://polyhaven.com/a/mud_forest) by eye-candy.xyz and [Forest Leaves 03](https://polyhaven.com/a/forest_leaves_03) by Rob Tuytel and Dimitrios Savva (both Poly Haven): the second scan's highest leaves laid on the first, darkened |
| `std_default` | Generated: flat, neutral grey |

Changes from the scans: colours are toned and desaturated, broad light and dark patches are evened out, part of
the ambient occlusion is multiplied into the colour, and roughness is remapped and stored in its alpha channel.
Terrains scale each layer to its average colour in [ground_colours.xml](../Assets/Terrain/ground_colours.xml).
Heights are rescaled around a shared middle, with rock slightly lower, ready for the height blending planned in
[decision 0009](Decisions/0009-parallax-occlusion-mapping.md). The normals of `std_cliffs_grey` are strengthened.
The 512 and 1024 pixel sets come from the 1K scans and the 4096 pixel set from the 4K scans. All three
`std_forest_floor` sets come from the 4K scans.
