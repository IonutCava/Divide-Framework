# Khronos glTF Sample Assets

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Models from the [Khronos glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets)
repository, used by `Projects/Rendering Experiments/Scenes/TestGLTF` to test glTF import and
shading. `Sponza` is also the engine's standard architecture model (`Projects/Games/Scenes/WarScene`,
the editor's Debug Objects menu) and `DamagedHelmet` is used by
`Projects/Rendering Experiments/Scenes/TestPBR`.

- Source commit: `e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea`.
- 135 models, 617 files, 525 MB.
- Every file under `Models/` and `LICENSES/` is an unmodified copy of the upstream file.

## These files are not under the repository's MIT licence

Each model keeps its own licence. `Models/<Name>/LICENSE.md` names the licences that apply to that
model. The copyright holders and credits are in the "Legal" section of `Models/<Name>/README.md`.
`LICENSES/` holds the full text of every licence used; a `LICENSE.md` links there for the
non-Creative-Commons ones and to creativecommons.org for the others. Keep `LICENSE.md`, `README.md`
and `LICENSES/` with any copy of a model: attribution depends on all three. Files the engine
derives from a model, such as cached geometry and compressed textures, carry the same terms.

The project uses these models for testing only, never commercially. A commercial project built on
this repository has to check every model it keeps. Most are CC0 or CC-BY 4.0. These are not, or
carry an extra condition:

| Model | Condition |
|---|---|
| `AntiqueCamera` | contains a UX3D trademark |
| `Box With Spaces` | contains a Khronos trademark |
| `BoxTextured` | contains a Cesium trademark |
| `BoxTexturedNonPowerOfTwo` | contains a Cesium trademark |
| `BrainStem` | Poser end user licence |
| `CarConcept` | contains a Khronos trademark |
| `CesiumMan` | contains a Cesium trademark |
| `CesiumMilkTruck` | contains a Cesium trademark |
| `ChronographWatch` | contains a Khronos trademark; contains a DGG trademark |
| `CompareAlphaCoverage` | contains a Khronos trademark |
| `CompareAmbientOcclusion` | contains a Khronos trademark |
| `CompareAnisotropy` | contains a Khronos trademark |
| `CompareBaseColor` | contains a Khronos trademark |
| `CompareClearcoat` | contains a Khronos trademark |
| `CompareDispersion` | contains a Khronos trademark |
| `CompareEmissiveStrength` | contains a Khronos trademark |
| `CompareIor` | contains a Khronos trademark |
| `CompareIridescence` | contains a Khronos trademark |
| `CompareMetallic` | contains a Khronos trademark |
| `CompareNormal` | contains a Khronos trademark |
| `CompareRoughness` | contains a Khronos trademark |
| `CompareSheen` | contains a Khronos trademark |
| `CompareSpecular` | contains a Khronos trademark |
| `CompareTransmission` | contains a Khronos trademark |
| `CompareVolume` | contains a Khronos trademark |
| `DamagedHelmet` | non-commercial use only |
| `DragonAttenuation` | non-commercial use only (Stanford 3D Scanning Repository) |
| `DragonDispersion` | non-commercial use only (Stanford 3D Scanning Repository) |
| `Duck` | SCEA Shared Source License 1.0 |
| `EnvironmentTest` | Adobe Stock licence |
| `GlassHurricaneCandleHolder` | contains a Khronos trademark |
| `MultiUVTest` | contains a Khronos trademark |
| `PotOfCoals` | contains a Khronos trademark |
| `ScatterTest` | contains a Khronos trademark |
| `Sponza` | CRYENGINE Limited License Agreement |
| `SunglassesKhronos` | contains a Khronos trademark |
| `VirtualCity` | 3DRT licence: for testing glTF tools only |

A trademark entry means the model shows a logo. The logo may be used as part of the model, under
its owner's usage guidelines, and nowhere else.

## Layout

```
LICENSES/                      full licence texts, shared by all models
Models/<Name>/LICENSE.md       licence and credits of one model
Models/<Name>/README.md        upstream description of what the model shows
Models/<Name>/glTF/            the model as .gltf with separate .bin and images, or
Models/<Name>/glTF-Binary/     the model as one .glb file
Models/<Name>/glTF-Draco/      the model as .gltf with a Draco-compressed .bin
```

The folders match the upstream repository, so the relative links inside each `LICENSE.md` work.
Upstream screenshots are not copied, so the images in the per-model `README.md` files do not
resolve here: see the upstream page of the model.

## Which variant is stored

Each model is stored once. It is the `.glb` when upstream provides one (102 models) and the plain
`.gltf` otherwise (30 models). `DamagedHelmet` stays a plain `.gltf` because the TestPBR scene
documents its texture files. `BrainStem`, `CesiumMan`, `Duck` are stored as their Draco-compressed variant
(`glTF-Draco/`), so the scene covers the Draco decoder: a skinned model, a large one and a small
one. Other upstream variants (KTX2/BasisU, meshopt, WebP, embedded base64, quantized) are not
stored: the engine has no decoder for the compressed ones, and the rest would show the same model
twice.

## Models that are not included

The engine cannot load or draw these upstream models yet. They are left out instead of being
shown wrongly. Add a model here, with its node in the TestGLTF scene, when its reason is gone.

Models that still show something useful without a feature are included and drawn without it.
For example, `CompareSpecular` and `SpecularTest` are drawn without their `KHR_materials_specular`
term. The known gaps are listed under "glTF import" in `docs/architecture/asset-pipeline.md`.

| Model | Reason |
|---|---|
| `AnimationPointerUVs` | It requires `KHR_lights_punctual`: lights stored in a model are not imported. |
| `ClearCoatCarPaint` | It requires `KHR_materials_clearcoat`: there is no clearcoat lobe. |
| `CommercialRefrigerator` | It requires `KHR_materials_transmission`: there is no transmission. |
| `CubeVisibility` | It requires `KHR_node_visibility`: node visibility is not read. |
| `DiffuseTransmissionTest` | It requires `KHR_lights_punctual`: lights stored in a model are not imported. |
| `DirectionalLight` | It requires `KHR_lights_punctual`: lights stored in a model are not imported. |
| `GlamVelvetSofa` | It requires `KHR_texture_transform` with different transforms on textures that share a UV set: the importer can only bake one transform per UV set. |
| `LightVisibility` | It requires `KHR_lights_punctual` and `KHR_node_visibility`: lights stored in a model are not imported; node visibility is not read. |
| `NodePerformanceTest` | Its 10,000 mesh nodes are more than the engine can hold in one scene (`Config::MAX_VISIBLE_NODES` is 8,192); the load crashed while the nodes were being added. |
| `PlaysetLightTest` | It requires `KHR_lights_punctual`: lights stored in a model are not imported. |
| `PotOfCoalsAnimationPointer` | It requires `KHR_materials_specular` and `KHR_materials_transmission` and `KHR_materials_volume`: the specular strength and colour factors are not read; there is no transmission; there is no volume absorption. It requires `KHR_texture_transform` with different transforms on textures that share a UV set: the importer can only bake one transform per UV set. |
| `RecursiveSkeletons` | Its skeleton has more nodes than one bone buffer holds (`Config::MAX_BONE_COUNT_PER_NODE` is 128), so the import is rejected. |
| `ScatterAnemone` | It requires `KHR_lights_punctual` and `KHR_materials_transmission` and `KHR_materials_volume`: lights stored in a model are not imported; there is no transmission; there is no volume absorption. It requires `KHR_texture_transform` with different transforms on textures that share a UV set: the importer can only bake one transform per UV set. |
| `SheenChair` | It requires `KHR_texture_transform` with different transforms on textures that share a UV set: the importer can only bake one transform per UV set. |
| `SheenCloth` | It requires `KHR_texture_transform` with different transforms on textures that share a UV set: the importer can only bake one transform per UV set. |
| `SheenTestGrid` | It requires `KHR_materials_sheen`: there is no sheen lobe. |
| `SheenWoodLeatherSofa` | Every texture is WebP (`EXT_texture_webp` is required) and the engine has no WebP decoder. |
| `SpecularSilkPouf` | It requires `KHR_materials_sheen` and `KHR_materials_specular`: there is no sheen lobe; the specular strength and colour factors are not read. |

## Models

| Model | Stored as | Licence (SPDX) | Copyright holders |
|---|---|---|---|
| `ABeautifulGame` | .glb | CC-BY-4.0 | ASWF, Ed Mackey |
| `AlphaBlendModeTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `AnimatedColorsCube` | .glb | CC0-1.0 | Public |
| `AnimatedCube` | .gltf | CC0-1.0 | UX3D |
| `AnimatedMorphCube` | .glb | CC0-1.0 | Public |
| `AnimatedTriangle` | .gltf | CC0-1.0 | Public |
| `AnisotropyBarnLamp` | .glb | CC-BY-4.0 | Copyright 2023 Wayfair, LLC |
| `AnisotropyDiscTest` | .glb | CC0-1.0 | Public |
| `AnisotropyRotationTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `AnisotropyStrengthTest` | .glb | CC0-1.0 | Public |
| `AntiqueCamera` | .glb | CC0-1.0, LicenseRef-LegalMark-UX3D | UX3D |
| `AttenuationTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `Avocado` | .glb | CC0-1.0 | Public |
| `BarramundiFish` | .glb | CC0-1.0 | Public |
| `BoomBox` | .glb | CC0-1.0 | Public |
| `BoomBoxWithAxes` | .gltf | CC0-1.0 | Public |
| `Box` | .glb | CC-BY-4.0 | Cesium |
| `Box With Spaces` | .gltf | CC0-1.0, LicenseRef-LegalMark-Khronos | Analytical Graphics, Inc., Khronos Group |
| `BoxAnimated` | .glb | CC-BY-4.0 | Cesium |
| `BoxInterleaved` | .glb | CC-BY-4.0 | Cesium |
| `BoxTextured` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Cesium | Cesium |
| `BoxTexturedNonPowerOfTwo` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Cesium | Cesium |
| `BoxVertexColors` | .glb | CC0-1.0 | Public |
| `BrainStem` | .gltf (Draco) | LicenseRef-Poser-EULA | Smith Micro Software, Inc. |
| `Cameras` | .gltf | CC0-1.0 | Public |
| `CarConcept` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Khronos | Darmstadt Graphics Group GmbH, Khronos Group |
| `CarbonFibre` | .glb | CC-BY-4.0 | Wayfair |
| `CesiumMan` | .gltf (Draco) | CC-BY-4.0, LicenseRef-LegalMark-Cesium | Cesium |
| `CesiumMilkTruck` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Cesium | Cesium |
| `ChairDamaskPurplegold` | .glb | CC-BY-4.0 | Wayfair |
| `ChronographWatch` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Khronos, LicenseRef-LegalMark-DGG | Darmstadt Graphics Group GmbH, Khronos Group |
| `ClearCoatTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `ClearcoatWicker` | .glb | CC0-1.0 | Public |
| `CompareAlphaCoverage` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareAmbientOcclusion` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareAnisotropy` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareBaseColor` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareClearcoat` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareDispersion` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareEmissiveStrength` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareIor` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareIridescence` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareMetallic` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareNormal` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareRoughness` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareSheen` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareSpecular` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareTransmission` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `CompareVolume` | .glb | LicenseRef-LegalMark-Khronos, CC0-1.0 | Khronos Group, Public |
| `Corset` | .glb | CC0-1.0 | UX3D |
| `Cube` | .gltf | CC0-1.0 | UX3D |
| `DamagedHelmet` | .gltf | CC-BY-4.0, CC-BY-NC-4.0 | ctxwing, theblueturtle_ |
| `DiffuseTransmissionPlant` | .glb | CC-BY-4.0, CC0-1.0 | Darmstadt Graphics Group GmbH, Public domain |
| `DiffuseTransmissionTeacup` | .glb | CC0-1.0 | Public domain |
| `DispersionTest` | .glb | CC-BY-4.0 | AGI |
| `DragonAttenuation` | .glb | LicenseRef-Stanford-Graphics, CC0-1.0 | Stanford University Computer Graphics Laboratory, Morgan McGuire, Public |
| `DragonDispersion` | .glb | LicenseRef-Stanford-Graphics, CC0-1.0 | Stanford University Computer Graphics Laboratory, Morgan McGuire, Public |
| `Duck` | .gltf (Draco) | SCEA | Sony |
| `EmissiveStrengthTest` | .glb | CC-BY-4.0 | AGI |
| `EnvironmentTest` | .gltf | LicenseRef-Adobe-Stock | Adobe |
| `FlightHelmet` | .gltf | CC0-1.0 | Public |
| `Fox` | .glb | CC0-1.0, CC-BY-4.0 | Public, tomkranis, @AsoboStudio and @scurest |
| `GlassBrokenWindow` | .glb | CC-BY-4.0 | Wayfair |
| `GlassHurricaneCandleHolder` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Khronos | Wayfair, LLC, Khronos Group |
| `GlassVaseFlowers` | .glb | CC0-1.0 | Public |
| `IORTestGrid` | .glb | CC0-1.0 | Public |
| `InterpolationTest` | .glb | CC0-1.0 | Public |
| `IridescenceAbalone` | .glb | CC-BY-4.0 | Abby Crawford, Eric Chadwick |
| `IridescenceDielectricSpheres` | .gltf | CC0-1.0 | Public |
| `IridescenceLamp` | .glb | CC-BY-4.0 | Wayfair, LLC |
| `IridescenceMetallicSpheres` | .gltf | CC0-1.0 | UX3D |
| `IridescenceSuzanne` | .glb | CC0-1.0 | UX3D, Pascal Schoen |
| `IridescentDishWithOlives` | .glb | CC-BY-4.0 | Wayfair, LLC |
| `Lantern` | .glb | CC0-1.0 | Microsoft, Frank Galligan |
| `LightsPunctualLamp` | .glb | CC-BY-4.0 | DGG |
| `MandarinOrange` | .gltf | CC-BY-4.0 | zamdreamer, Wayfair |
| `MaterialsVariantsShoe` | .glb | CC-BY-4.0 | Shopify |
| `MeshPrimitiveModes` | .gltf | CC0-1.0 | Public |
| `MeshoptCubeTest` | .gltf | CC0-1.0 | Public |
| `MetalRoughSpheres` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `MetalRoughSpheresNoTextures` | .glb | CC0-1.0 | Public |
| `MorphPrimitivesTest` | .glb | CC-BY-4.0 | ft-lab, Frank Galligan |
| `MorphStressTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `MosquitoInAmber` | .glb | CC-BY-4.0 | Sketchfab |
| `MultiUVTest` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Khronos | Hilo 3D, Khronos Group |
| `MultipleScenes` | .gltf | CC0-1.0 | Public |
| `NegativeScaleTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `NodeVisibilityTest` | .glb | CC0-1.0 | Public |
| `NormalTangentMirrorTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `NormalTangentTest` | .glb | CC0-1.0 | Analytical Graphics, Inc. |
| `OrientationTest` | .glb | CC-BY-4.0 | Unknown |
| `PointLightIntensityTest` | .glb | CC0-1.0 | Public |
| `PotOfCoals` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Khronos | Darmstadt Graphics Group GmbH, Khronos Group |
| `PrimitiveModeNormalsTest` | .gltf | CC0-1.0 | public |
| `RiggedFigure` | .glb | CC-BY-4.0 | Cesium |
| `RiggedSimple` | .glb | CC-BY-4.0 | Cesium |
| `ScatterPlant` | .glb | CC-BY-4.0, CC0-1.0 | Darmstadt Graphics Group GmbH, Public domain |
| `ScatterTest` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Khronos | Darmstadt Graphics Group GmbH, Khronos Group |
| `ScatteringSkull` | .glb | CC0-1.0 | Public |
| `SciFiHelmet` | .gltf | CC0-1.0 | Public |
| `SimpleInstancing` | .glb | CC0-1.0 | Public |
| `SimpleMaterial` | .gltf | CC0-1.0 | Public |
| `SimpleMeshes` | .gltf | CC0-1.0 | Public |
| `SimpleMorph` | .gltf | CC0-1.0 | Public |
| `SimpleSkin` | .gltf | CC0-1.0 | Public |
| `SimpleSparseAccessor` | .gltf | CC-BY-4.0 | Public |
| `SimpleTexture` | .gltf | CC0-1.0 | Public |
| `SpecGlossVsMetalRough` | .glb | CC-BY-4.0 | Microsoft |
| `SpecularTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `Sponza` | .gltf | LicenseRef-CRYENGINE-Agreement | Crytek |
| `StainedGlassLamp` | .gltf | CC-BY-4.0 | Wayfair |
| `SunglassesKhronos` | .glb | CC-BY-4.0, LicenseRef-LegalMark-Khronos | Darmstadt Graphics Group GmbH, Khronos Group |
| `Suzanne` | .gltf | CC0-1.0 | UX3D |
| `TextureCoordinateTest` | .glb | CC0-1.0 | Analytical Graphics, Inc. |
| `TextureEncodingTest` | .glb | CC0-1.0 | Public |
| `TextureLinearInterpolationTest` | .glb | CC0-1.0 | Public |
| `TextureSettingsTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `TextureTransformMultiTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `TextureTransformTest` | .gltf | CC0-1.0 | Microsoft |
| `ToyCar` | .glb | CC0-1.0 | Public |
| `TrafficCone` | .glb | CC-BY-4.0, CC0-1.0 | hinndia, PolyHaven |
| `TransmissionOrderTest` | .glb | CC0-1.0 | Public |
| `TransmissionRoughnessTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `TransmissionTest` | .glb | CC0-1.0 | Public |
| `TransmissionThinwallTestGrid` | .glb | CC0-1.0 | Public |
| `Triangle` | .gltf | CC0-1.0 | Public |
| `TriangleWithoutIndices` | .gltf | CC0-1.0 | Public |
| `TwoSidedPlane` | .gltf | CC0-1.0 | UX3D |
| `USDShaderBallForGltf` | .glb | CC-BY-4.0 | Eric Chadwick |
| `Unicode❤♻Test` | .glb | CC0-1.0 | Public |
| `UnlitTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `VertexColorTest` | .glb | CC-BY-4.0 | Analytical Graphics, Inc. |
| `VirtualCity` | .glb | LicenseRef-3DRT-Testing | 3DRT |
| `WaterBottle` | .glb | CC0-1.0 | Public |
| `XmpMetadataRoundedCube` | .glb | CC-BY-4.0 | Adam Morris |

## Updating

Copy the chosen variant folder, `LICENSE.md` and `README.md` of each model from the upstream commit,
copy `LICENSES/`, and update the commit above. The unit tests tagged `[gltf_samples]` fail and
name the model when a model here has no licence file, is stored in two variants, or is not placed
in the TestGLTF scene.
