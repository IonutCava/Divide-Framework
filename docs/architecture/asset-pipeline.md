# Asset pipeline

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points

Engine-owned asset paths under `assets/` use lowercase directory names and extensions. Third-party trees listed in `vendoredTrees` in `Tools/CheckAssetPaths.mjs` (`assets/models/glTF-Sample-Assets/`) keep their upstream spelling, so their licence links stay valid; references to them use that exact spelling. Asset filename stems preserve their authored case. References use the same spelling on every platform. Logical resource names, scene node names and shader section names retain their own case. Run `node Tools/CheckAssetPaths.mjs` to check tracked asset names, import sidecars, scene model and texture references, C++ shader-asset includes, engine shader filenames, and shader atom includes against the Git index.

- `Source/Geometry/Importer/MeshImporter.cpp` loads and caches geometry and animation.
- `Source/Geometry/Importer/DVDConverter.cpp` converts imported scene data.
- `Source/Geometry/Shapes/Mesh.cpp` and `SubMesh.cpp` own runtime geometry and partitions.
- `Source/Platform/Video/Buffers/VertexBuffer/VertexBuffer.cpp` manages shared geometry buffers.
- `Source/Platform/Video/Textures/Texture.cpp` loads and creates textures.
- `Source/Utility/ImageTools.cpp` decodes images and manages texture caches.

## Geometry flow and ownership

`MeshImporter` loads a compatible cache when available. Otherwise, Assimp data
passes through `DVDConverter`, which normalizes the source scene, extracts
optional animation and skinning data, optimizes geometry, and builds LoD data
before writing the cache. Import settings that change geometry must also
participate in cache identity.

A mesh owns one shared `VertexBuffer`; submeshes refer to vertex/index
partitions and material data rather than allocating duplicate geometry.
Resource handles represent owned references. Transfer a reference when moving
ownership, and acquire a separate reference when another object must retain it.
Texture assignment consumes an owned reference and releases the previous one
when a slot changes.

`VertexBuffer::commitData()` compacts the CPU layout to the attributes in use.
Full layout changes replace the GPU buffers; incremental changes update them.
Keep attribute-presence metadata, material layouts, indices, and LoD partitions
consistent before publishing a new layout. CPU copies may be discarded when
runtime updates do not need them.

Geometry cache files sit directly in the geometry cache folder. A model in a
sub-folder of `assets/models/` gets a flat cache stem from
`Import::FlatGeometryCacheFileName`: a fixed-length digest of the source cache
key, so nested paths stay distinct without exceeding filesystem name limits
(`loadMeshDataFromFile`). A warm load refuses a geometry or animation cache
whose stored model name or path does not match the request. If geometry loads
warm but the matching `DVDAnim` is missing or mismatched, `loadMesh` forces a
cold Assimp reimport instead of aborting.

The cache holds the imported materials as well as the geometry. Bump the
geometry cache version when a change to `DVDConverter` alters what an import
produces, materials included, so existing caches are rebuilt from the source
model. The version is the newest entry of
`Import::GEOMETRY_CACHE_VERSION_HISTORY` in `MeshImporter.h`: bump it by
appending an entry with the next number and the change. Two branches that bump
in parallel append at the same line, so git reports a merge conflict, and a
`static_assert` rejects a history whose versions do not strictly increase. The
later branch therefore renumbers rather than shipping a second layout under a
version that is already in use.

Submesh and material resources carry the model's asset path in their
descriptor (`MeshImporter::loadMesh`, `loadSubMeshMaterial`), and a material
also carries its index in the model (`Import::MaterialData::index`). Two
models, or two materials of one model, may therefore use the same name without
sharing the resource, while submeshes that use the same material still share
it.

Render passes prepare nodes in parallel, and every submesh of a mesh reaches
the same `VertexBuffer`, so `commitData()` can be called from several threads
in one frame. One caller uploads under a per-buffer lock; the others wait on
that lock and return without uploading. The queued-refresh flag is cleared
only after both GPU buffers exist, so a caller that sees it clear never reads a
buffer that is still being replaced. The lock is taken only while a refresh is
queued; steady-state frames pay one atomic load per call.

Before changing geometry import or upload, check cache compatibility,
transforms, attribute layouts, index widths, partitions, and ownership.

### glTF import

glTF is the reference format ([TestGLTF](rendering.md#testgltf-test-scene)
loads the Khronos sample set). The target is to draw a model as its authoring
tool does, so the importer does not clamp or replace a value the model
authored. What `DVDConverter` does for glTF, and what it cannot do yet:

- **Alpha:** `alphaMode` decides, nothing is guessed from the textures
  (`Import::AlphaMode`). `OPAQUE` switches transparency off, `MASK` makes a
  depth-writing cutout at the material's `alphaCutoff` (0.5 when the model
  leaves it out) and `BLEND` blends. The alpha of the base colour factor
  is applied once: Assimp also reports it as the material's opacity.
- **Samplers:** `wrapS` and `wrapT` set the sampler's U and V wrap, each on
  its own (Assimp reports no W for a 2D texture, so W keeps the default).
  The importer resets the map modes before every texture query, so a texture
  never inherits the previous one's modes. `minFilter` and `magFilter` set
  its filters. A `minFilter` without a mipmap mode samples level 0 only.
  Either filter set to nearest turns anisotropic filtering off. A sampler
  without filters keeps the engine defaults (linear, trilinear, anisotropic).
- **Material factors:** `normalTexture.scale` multiplies X and Y of the
  sampled normal and `occlusionTexture.strength` blends the occlusion texture
  towards 1. Both reach the shader unclamped, in `NodeMaterialData::_factors`
  with the alpha cutoff.
- **Specular and IOR:** `KHR_materials_specular` (`specularFactor`,
  `specularColorFactor`) and `KHR_materials_ior` (`ior`) set a
  metallic-roughness material's dielectric reflectance:
  F0 = `min(((ior - 1) / (ior + 1))^2 * colour, 1) * factor` and F90 =
  `factor`, for direct light and image-based lighting alike, and the diffuse
  is weighted by `1 - max(F0)`. The values are imported as authored
  (`Import::MaterialData::dielectricSpecularColour`, `dielectricSpecularFactor`,
  `ior`; `Material::Properties::dielectricSpecular`): the colour may exceed 1
  and an IOR of 0 reflects everything. A material whose values give the
  defaults (F0 0.04, F90 1) has no specular section and builds its shaders
  without `USE_DIELECTRIC_SPECULAR`; the others store
  `(reflectance(ior) * colour, factor)` in their extension block (see
  [Material extension blocks](rendering.md#material-extension-blocks)). The
  extension's strength texture, which Assimp reports in specular slot 0, is
  not bound as a Blinn-Phong specular map. The editor's material panel edits
  the three values, and a saved material keeps them under `dielectricSpecular`.
- **UV sets:** each texture samples the set its `texCoord` names. A material
  keeps a set index per texture slot (`Material::setTextureUVMapping`) and the
  importer reads the second set (`TEXCOORD_1`) only when one of a submesh's
  textures samples it (`Import::SamplesUVSet`), into its own vertex stream
  (`AttribLocation::TEXCOORD1`, `VertexBuffer::getTexCoords1`). A mesh that
  never samples the second set stores no second UV and builds its shaders
  without `USE_SECOND_UV`. A texture that names set 2 or higher, or a set the
  mesh does not have, logs `MATERIAL_TEXTURE_UV_SET_MISSING` and samples the
  first set (`ResolveUVSets`, `Material::MAX_UV_SETS` is 2).
- **Texture transforms:** `KHR_texture_transform` is applied per texture in
  the fragment shader, not baked into the UVs: Assimp's
  `aiProcess_TransformUVCoords` is off, because it can bake only one transform
  per UV set. `UVTransformFromAssimpGLTF` recovers
  the authored offset, rotation and scale from Assimp's encoding and
  `ToAffine` turns them into the glTF `T * R * S` matrix, in the engine's
  flipped V. The matrices live in the material's extension block (see
  [Material extension blocks](rendering.md#material-extension-blocks)); a
  material without a transform has no block and builds its shaders without
  `USE_TEXTURE_TRANSFORM`. Other formats keep Assimp's own transform
  semantics (`UVTransformFromAssimp` stores them in `UVTransformSpace::AssimpBake`
  so `ToAffine` matches Assimp's `S * R` bake exactly, including non-uniform
  scale with rotation, and folds wrap-dependent whole-unit translations when
  rotation is zero). A non-uniform scale with rotation has no exact
  `KHR_texture_transform` form for the editor, so import logs
  `MATERIAL_TEXTURE_UV_TRANSFORM_SHEAR` while still drawing the Assimp bake.
  Missing tangents are generated from the normal map's UV set after that
  slot's transform (`GenerateTangents`), so the tangent frame matches
  `SLOT_UV`. A material saved to XML writes a slot's `uvSet` and `uvTransform`
  (with its `space`) when they differ from the imported baseline
  (`captureImportedUVMappings`), including explicit resets to set 0 and the
  identity transform.
- **Vertex colours:** `COLOR_0` multiplies the base colour, alpha included.
  Colours are stored as 16-bit unsigned normalised values
  (`VertexBuffer::PackColour`): 8 and 16-bit colours are kept exactly and float
  colours, which glTF limits to [0, 1], are rounded to the nearest 1/65535. They
  live beside the vertices (`VertexBuffer::getColours`), so a mesh without
  colours stores none, has no colour attribute and builds its shaders without
  `USE_VERTEX_COLOUR`.
  Vertex colours from other formats (FBX, OBJ, PLY) multiply the base colour
  the same way.
- **Normals:** a primitive without normals is flat shaded, as glTF requires
  (`UseFlatNormals`). Other formats keep the smoothed normals, and so does a
  glTF scene with a skinned primitive that lacks normals: Assimp's flat-normal
  step splits vertices without copying their bone weights. Normals and
  tangents are normalised on import, because they are stored
  signed-normalised.
- **Tangent sign:** the handedness of the tangent frame (the `w` of a glTF
  tangent) is kept. Assimp carries it as the bitangent's direction,
  `LoadSubMeshGeometry` reads it back, `VertexBuffer::modifyTangentValue`
  stores it in the sign bit of the packed tangent, and `computeTBN`
  (`vertexatoms/lightingDefaults.vert`) flips the bitangent with it. Mirrored
  texture layouts, and most of Sponza, need it.
- **Triangles:** only triangles that repeat a vertex are removed as
  degenerate. Assimp's area test is off (`AI_CONFIG_PP_FD_CHECKAREA`): it
  deleted every triangle of small, dense meshes.
- **Greyscale colour images:** a one or two channel image used as an sRGB
  texture is expanded to RGBA, because no sRGB format has fewer channels.
- **Animation:** only skeletal animation plays. A model that animates nodes
  or morph targets without a skin loads in its rest pose and logs
  `WARN_IMPORTER_ANIMATION_WITHOUT_SKIN`. Every node of a skinned model becomes
  a bone, so a model with more than `Config::MAX_BONE_COUNT_PER_NODE` nodes is
  rejected with `ERROR_IMPORTER_BONE_LIMIT`.
- **Failed imports:** a model that cannot be imported logs the reason and
  `ERROR_SCENE_MODEL_NOT_LOADED`; the scene loads without that node.
- **Draco:** Assimp is built with the overlay port's `draco` feature, so
  `KHR_draco_mesh_compression` primitives decode during import with no extra
  importer setting. Draco quantises positions, so some triangles of a
  compressed file repeat a corner position; `aiProcess_FindDegenerates` drops
  these zero-area triangles, and a Draco file can import with slightly fewer
  triangles than its uncompressed source. An Assimp build without the feature
  fails the import with "Draco mesh compression not supported".
- **Assimp patches:** the overlay port (`Source/CMakeHelpers/OverlayPorts/assimp/`)
  patches two Assimp 6.0.5 behaviours that break `KHR_materials_specular`.
  `validate-sparse-texture-slots.patch` lets `aiProcess_ValidateDataStructure`,
  which Debug builds run, accept a texture type whose slots have a gap: the glTF
  importer always puts the specular colour texture in slot 1 and the strength
  texture in slot 0, so a material with only the colour texture failed
  validation and the import was rejected (`SpecularTest`). Only a slot used
  twice is still an error. `gltf-specular-keep-zero-factor.patch` keeps the
  extension when its `specularFactor` is 0 and its colour is white; Assimp
  dropped it, so the material got the default specular instead of none.

Known gaps. A model that needs one of these is drawn without it:

| Feature | State | What closing it takes |
|---|---|---|
| Third and later UV sets (`TEXCOORD_2` and up) | Textures that name them sample the first set | Raise `Material::MAX_UV_SETS` and add a vertex stream per set |
| `texCoord` inside `KHR_texture_transform` | Ignored: Assimp 6.0.5 does not read it, so the texture keeps the top-level `texCoord`. No sample model sets a different value | Read the extension's `texCoord` in the importer |
| Height maps with a UV set or transform | Parallax (`fragmentatoms/parallax.frag`) samples the height map with the first set, untransformed. glTF has no height map, so no glTF model is affected | Route the parallax UVs through the slot's set and transform |
| Point and line primitives | Removed at import (`g_removeLinesAndPoints`) | A topology per submesh through the geometry, culling and pipeline paths |
| Morph targets, node animation, `KHR_animation_pointer` | Rest pose only | Blend shapes in the vertex pipeline; node tracks driving scene nodes |
| Cameras, `KHR_lights_punctual` | Not imported | Create camera and light nodes from the Assimp scene |
| `KHR_materials_transmission`, `volume`, `dispersion`, `diffuse_transmission` | Drawn opaque or blended. `ior` already sets the reflectance | A refraction pass that reads the scene colour, and the material inputs |
| `KHR_materials_specular` textures (`specularTexture`, `specularColorTexture`) | Not sampled: the factors alone set F0 and F90 | Sample both in `initMaterialProperties`; each needs its own texture slot, since the strength texture is not a Blinn-Phong map |
| `KHR_materials_clearcoat`, `sheen`, `iridescence`, `anisotropy` | The base material only | One BRDF term each, with its factors and textures |
| `KHR_materials_variants`, `KHR_node_visibility` | The default variant, everything visible | Expose the choices on the mesh node |
| `EXT_meshopt_compression`, KTX2/BasisU, WebP | No decoder | A meshopt decode before Assimp, which has none; a KTX2 and a WebP path in `ImageTools` |
| Block compression | Textures are stored as BC7 in the DDS cache, which is close to the source but not identical | Nothing planned |

### Alpha mode of other formats

Formats other than glTF do not say how alpha is meant (`Import::AlphaMode::FROM_CONTENT`),
so the material decides from its content (`Material::Properties::Overrides::alphaModeFromContent`,
`Material::AlphaTestedFromContent`):

- Transparency from the alpha of the base colour texture, or of an opacity
  map read from its alpha, is a cutout when at most
  `TextureTransparencyInfo::CUTOUT_PARTIAL_SHARE` (10%) of the visible texels
  have partial alpha (bytes `PARTIAL_ALPHA_MIN` to `PARTIAL_ALPHA_MAX`, 26 to
  229). That leaves room for the antialiased rim of a leaf or a fence. More
  partial alpha than that blends.
- A base colour alpha below 1, and an opacity map read from its red channel,
  blend: the alpha scan does not see the red channel.
- Cutouts from content use `Config::ALPHA_DISCARD_THRESHOLD` as their cutoff.
  Setting the alpha-tested override (`Material::Properties::alphaTested`) turns
  the detection off for that material, whether code sets it (vegetation marks
  its leaf cards as cutouts) or the editor toggles it; undoing the toggle turns
  it back on. Saved materials store both values, and a file without
  `alphaModeFromContent` keeps what the importer chose.

The alpha scan's counts are cached with the texture's metadata
(`Texture.cpp`, `TRANSPARENCY_CACHE_VERSION`).

### Material textures

`DVDConverter` (`LoadSubMeshMaterial`) maps Assimp texture types to material
slots. Rules that are easy to get wrong:

- **Texture lookup** (`DVDConverter::detail::FindTextureFile`), in this order:
  1. An image stored inside the model file (glTF binary, FBX). It is written
     to `Cache/geometry/embedded/<lowercase model file name>-<hash of the model path>/<index>.<type>`
     (`EmbeddedImageDirectory`; short, because the texture cache mirrors
     the path and Windows limits its length) so the
     texture loader and the DDS cache read an ordinary file. The type comes
     from the image bytes (`png`, `jpg`, `ktx2`, `webp`), then from the
     model's label. An uncompressed or unrecognised embedded image is skipped
     and the lookup carries on with the steps below.
  2. Next to the model file, at the relative path the model authored, with
     `%XX` escapes decoded when the literal name does not exist. This is the
     glTF rule and keeps a model folder self-contained
     (`assets/models/glTF-Sample-Assets/Models/<Name>/glTF/`).
  3. `assets/textures/<path as the model authored it>`.
  4. By file name alone in `assets/textures/<model folder>/`, where the model
     folder is the folder that holds the model file
     (`assets/models/legacymaterials/` reads `assets/textures/legacymaterials/`).

  Steps 3 and 4 also try the `png`, `jpg`, `jpeg`, `tga` and `dds` extensions.
  A same-named file directly in `assets/textures/` therefore wins over the
  model folder. A texture that no step finds leaves its slot empty and logs
  `MATERIAL_TEXTURE_NOT_FOUND`.
- **glTF metallic-roughness:** Assimp publishes the packed texture as
  `aiTextureType_GLTF_METALLIC_ROUGHNESS`. It is bound to the metalness slot
  and read by `getTextureOMR` (`fragmentatoms/materialData.frag`) with the glTF
  layout: G is roughness, B is metallic. A packed texture with another channel
  order has to be converted first.
- **Packed or separate:** `Material::Properties::UsesPackedMetallicRoughness`
  decides. The metalness texture is packed when it has three or more channels
  (`Texture::numChannels()`, which counts block-compressed formats too) and no
  roughness texture is bound. The channel count cannot decide alone: the DDS
  cache stores every image in a colour block format, so a single-channel
  metalness map reports one channel as a source image and four as its cached
  copy. Known gap: a single-channel metalness map with no roughness texture is
  read as packed once it is served from the cache. Closing it needs the source
  channel count stored with the cached copy.
- **Occlusion:** Assimp publishes a glTF occlusion texture as
  `aiTextureType_LIGHTMAP`. It is accepted as occlusion only for glTF
  materials, because other formats use that type for real lightmaps. The
  shader reads the red channel, so the occlusion and metallic-roughness slots
  may share one image.
- **Emissive:** the material's emissive colour multiplies its emissive
  texture (see [Material inputs](rendering.md#material-inputs)), so
  `Import::EmissiveFactor`
  (`Source/Geometry/Importer/Headers/MeshImporter.h`) turns the imported
  colour into that factor.
  - A glTF material keeps its `emissiveFactor` as authored, black included,
    scaled by `KHR_materials_emissive_strength` when present.
  - Other formats often pair an emissive texture with a black emissive colour
    and expect the texture to glow, so black becomes white there. This applies
    only when the texture is sampled: a slot whose blend operation maps to
    `TextureOperation::NONE` keeps its colour.
  - The strength is read for glTF only, because Assimp's classic FBX path
    already multiplies its emissive factor into the colour. Known gap: a Maya
    Stingray PBS material in an FBX file publishes its emissive intensity
    separately, and that intensity is ignored.
  - Submesh node XML saved before this rule stores the old colour and
    overrides the import. A non-glTF material saved with a black emissive
    colour and an emissive texture stays black: set its emissive colour to
    white in the editor or remove the `<emissive>` entry from the node XML.
    No scene in the repository is affected.
- **Legacy materials:** Blinn-Phong materials (OBJ, Collada, 3DS, FBX, or a
  material with no shading model) become metallic-roughness at import, with
  roughness from the exponent `AI_MATKEY_SHININESS` and the specular
  intensity. See
  [Legacy materials](rendering.md#legacy-materials).
- **Specular maps:** `aiTextureType_SPECULAR` is bound only to
  specular-glossiness (`PBR_SG`) materials, as the specular-glossiness
  texture: RGB is `F0`, alpha scales glossiness. A legacy (converted) material
  folds the map's mean into its roughness instead (see
  [Legacy materials](rendering.md#legacy-materials)). Other materials, and
  maps that cannot be decoded, log the map as unsupported and drop it.
- **Texture operation and wrap:** Assimp leaves the blend operation and wrap
  modes untouched when a texture does not specify them, so `LoadSubMeshMaterial`
  resets them before every lookup (`getTexture`). Without the reset one
  texture's operation leaks into the next slot.
- **Colour space:** base colour, emissive and specular-glossiness textures are
  sRGB. Normal, metallic-roughness and occlusion textures are linear.

See [Physically based shading](rendering.md#physically-based-shading) for how
the shaders use these inputs.

## Texture flow

`Texture::loadInternal()` decodes assets into `ImageData`, then prepares and
uploads the requested layers, faces, formats, and mip levels. A comma-separated
asset list uses one directory. Keep serialized material paths within that
directory.

Texture colour space is selected per material slot. Colour maps may use sRGB;
normal and other data maps use linear values. Keep decoded CPU pixels in the
same row orientation as the uploaded image so tools that inspect texture data
sample the intended texels.

STB decodes standard image formats; authored `.dds` assets are read with
Basis Universal, as described below. Cache readers must reject
incompatible data, and writers publish a completed file only after conversion
succeeds. Keep cache keys tied to their inputs and encoding so stale data is not
reused after a format change.

### Block compression and the DDS cache

Basis Universal (`basisu`, vcpkg) is the only block-compression library, on
every platform. `Utility/Headers/TextureCompression.h` wraps it:

- `ImageTools::CompressMipChain` takes RGBA8 texels in upload row order and
  returns a full mip chain of BC1, BC3, BC4, BC5 or BC7 blocks. Mips are
  resampled with the requested `MipMapFilter`, in linear space for sRGB
  images. Normal maps are renormalised per level. When alpha is opacity, linear
  colour is weighted by alpha while filtering, and alpha-tested images keep
  their coverage on every level. Coverage counts the texels the alpha test
  keeps: alpha bytes at or above `ImageTools::AlphaTestThreshold`, the smallest
  byte whose value reaches the material's alpha cutoff
  (`ImportOptions::_alphaCutoff`, `Config::ALPHA_DISCARD_THRESHOLD` unless a
  glTF `MASK` material states another). A level whose
  coverage already matches keeps its alpha; otherwise alpha is scaled only as
  far as the match needs.
- `ImageOutputFormat::AUTO` selects BC7 for colour, data and normal maps,
  including single-channel sources. Request BC4 explicitly to halve their size.
  Normal maps stay three-channel because `getNormalMap` reads `.rgb` and uses
  the vector length. BC2, BC6 and BC3_RGBM have no encoder and fall back to
  BC7 with a warning; BC1a falls back to BC3.
- `ImageData::appendCompressedLayer` appends a compressed layer built from
  memory, for textures generated at load such as the decal arrays. Every layer
  must match the first one's format, size and mip count. The first level is
  decoded for CPU inspection, as for cached files.

`ImageData::loadFromFile` always converts source images through the cache. The
runtime never reads a source image directly, except as the first-load stand-in
described below. `ImageData::loadUncooked` decodes a source as authored; the
cook, tools and tests use it.

- The cache file is `<source name>.<key>.dds` in the folder that
  `DDSCache::CacheDirectory` returns. The key hashes the output format, colour space, normal-map flag, alpha mode, mip settings,
  image origin, `Config::TextureCache::PROFILE_VERSION` and the content hash of
  the source, so a change to any of them writes a new file. An alpha-tested
  image cooked for a cutoff other than `Config::ALPHA_DISCARD_THRESHOLD` also
  hashes the cutoff, so one source used at two cutoffs gets two files. Replaced entries
  stay on disk until the cache folder version changes.
- The writer decodes the source with STB in upload row order, compresses it and
  writes a DX10 DDS with `basisu::write_dds_file`, through `DDSCache::Write`.
- The reader parses cache files with `basist::dds_transcoder` and uploads the
  stored blocks without flipping. It also keeps a decoded RGBA8 copy of the
  first level for CPU inspection (`ImageData::getColour`).
- The reader rejects a cache file whose size differs from the source image, or
  whose block format differs from the one the import options resolve to. The
  loader then deletes the file and converts the source again. A valid file
  whose format or size differs from the layers already loaded is kept, and the
  layer load fails with an error, because converting again would produce the
  same file.
- Sources narrower or shorter than one 4x4 block skip the cache and load raw
  every time. Block compression saves nothing at that size, and basisu cannot
  read back the DDS it writes for a one-texel-tall image. The probe reports a
  top-down BMP with a negative height, so the check uses the absolute extent.
- Sources that are not 8 bits per channel, textures that request a non-byte
  `GFXDataFormat`, and textures that set `ImageOutputFormat::UNCOMPRESSED` cook
  to `<source name>.<key>.dvdtex` instead. It holds the decoded, converted and
  resized texels at the requested precision, with no block compression and a
  single mip level (the terrain heightfield, weather, curl and noise-volume
  textures, HDR sources). The first layer of a texture decides the layout of
  every later layer.
- `ImportOptions::_applyImageOrigin = false` keeps the file's row order, for
  data that is not an image, such as the Sky noise volumes stored as one strip
  of slices.
- With `debug.cache.enabled` or `debug.cache.textureDDS` off, every load skips
  the cache read, cooks again, replaces the entry and loads the written result.
  A compressed load waits for its cook; it never uploads the source.
- When a compressed cook is not yet cached and the load does not wait for it,
  the texture uses the decoded, uncompressed source until the cooked file
  exists. A failed cook is logged and falls back to the same data.

### Cache identity

`SourceIndex::ContentHash` (`Utility/Headers/SourceIndex.h`) returns the content
hash of a source file. `Cache/SourceIndex_v<N>.bin` maps each source path
(relative to the working directory when it lies under it) to its size,
modification time and hash. When the size and time still match, the stored hash
is used without reading the file; otherwise the file is read once, hashed
and recorded, and the texture cook decodes from those same bytes. Each entry
stores its path and a lookup whose path differs is a miss. The index is written
every `Config::SourceIndex::FLUSH_INTERVAL` new entries and at shutdown
(`Texture::OnShutdown` calls `SourceIndex::Flush`, which does nothing when
nothing is unsaved), through a per-process temporary file and a rename.
`Config::SourceIndex::VERSION` names its layout. `SourceIndex::HashBytes` is a
local splitmix64-style 64-bit hash. A file replaced by one of the same size with
its modification time preserved keeps its old hash until the index entry is
dropped; this is a known blind spot of the size and time check.

- Geometry (`Import::ImportData`, `.DVDGeom`) and animation (`.DVDAnim`) caches
  store a combined hash of every file Assimp opened during the import
  (`RecordingIOSystem` in `DVDConverter.cpp`: the model, an OBJ's `.mtl`, a
  glTF's buffers). The geometry header lists those files relative to the model
  directory, and `ImportData::hashSourceFiles` hashes exactly that list on load.
  A different hash, or a file that cannot be read, is a cache miss. Geometry
  that has animations loads from its cache only when the animation cache exists
  with the same hash; that validated buffer is handed to the animator, so the
  file is read once. Otherwise the model is imported again, geometry included.
- Vegetation placement caches store the hash of the terrain heightfield and the
  grass and tree density maps.
- Content explorer previews cook through the same cache, so browsing a large
  folder adds an entry per image to `Cache/texturedata`.
- `debug.cache.geometry` and `debug.cache.vegetation` off: the model or the
  placement is built again and its cache entry replaced. Shaders already work
  this way: `ShaderProgram::SaveToCache` writes whether or not the switch is on.

Images uploaded before their cook finishes (a conversion still running on
first load) must render like their cached copy. When an 8-bit RGBA image's
alpha is opacity (`ImportOptions::_alphaChannelTransparency`, not a normal
map), `loadFromFile` builds levels 1 and below with
`ImageTools::GenerateLowerMips`, which filters exactly as `CompressMipChain`
does, including the alpha-coverage step. Later layers of an array follow the
first layer, so every layer has the same mip count. A grey-plus-alpha source
loads as grey, grey, grey, alpha, the layout of its cached copy. When its alpha
holds data, a reference-size resize filters it without alpha weighting and
keeps alpha linear in sRGB images (`STBIR_RGBA_NO_AW`). Both GPU backends generate only the levels an
upload leaves missing and keep a supplied full chain, so alpha-tested foliage
keeps its coverage at a distance on every load path. The
cost is CPU filtering on the loading thread for those images only; see the
hidden `[perf]` test "Mip generation time for one 2048 x 2048 alpha-tested
layer" for a measurement.

Authored `.dds` files bypass the cache until profiles land (plan PR-2). `ImageData::loadDDS` reads them with
`basist::dds_transcoder` and brings them to the engine's lower-left origin:

- BC1 to BC5 files keep their stored blocks and levels. Block rows are
  reordered and the rows inside each block are flipped, which is lossless when
  every level is a whole number of blocks tall or shorter than one block.
- BC7 blocks cannot be flipped in place, so each level is decoded, flipped and
  re-encoded to BC7 with the fast preset.
- Uncompressed files, BC1 to BC5 levels that end in a partial block row, and
  files resized to a reference size (the first level only) decode to RGBA8.
  The resize weights colour by alpha only when alpha is transparency
  (`ImportOptions::_alphaChannelTransparency`); alpha that holds data is
  resized as an independent channel.
- BC1 always uploads as BC1 with alpha, so opaque and punch-through files can
  share an array. A file is treated as opaque when no block of its first level
  uses punch-through transparency; headers do not flag it reliably.
- Cubemap faces and array layers keep their file order: +X, -X, +Y, -Y, +Z,
  -Z, the DDS and graphics API face order. No face is swapped on load.

The encoder keeps no per-context state: `TextureCompression` initialises
basisu's tables once per process, so conversions run in parallel without locks.

Background DDS conversions can take minutes for large textures in Debug builds,
so they never share a pool with frame work. `ImageData::loadFromFile` queues
them on the pool `DDSCache::ConversionPool()` returns (`LOW_PRIORITY`) with
`DDSCache::ConversionPriority()` (`TaskPriority::DONT_CARE_NO_IDLE`). Nothing
else changes what that pool offers the frame:

- `SceneGraph::sceneUpdate` and the other frame `Parallel_For` loops run on
  `HIGH_PRIORITY`. Conversions never occupy its workers, so those loops keep
  their helpers, and `Project::onFrameStart`'s `waitForAllTasks` after a scene
  switch no longer waits behind a backlog of encodes.
- `DONT_CARE_NO_IDLE` keeps a task wait on the conversion pool from starting an
  encode on the waiting thread. `ProjectManager` queues deferred scene saves at
  `TaskPriority::HIGH` on that pool, which jumps the conversion backlog, so a
  manual save that waits for an autosave never waits for encodes. Shader cache
  driver-binary writes also queue at `TaskPriority::HIGH`, so their payloads do
  not sit in memory behind the backlog. Variant pruning queues at the default
  priority and runs after the backlog drains.
- A load that needs the converted file at once (`ImportOptions::_waitForDDSConversion`,
  and later layers of an array whose first layer came from the cache) runs the
  conversion inline on the loading thread with `TaskPriority::REALTIME`, and
  waits on the same pool object.
- The conversion pool scales with the hardware (`ThreadPoolSizing::LowPriorityWorkers`):
  2 workers up to 23 hardware threads, then one more per 8 threads, capped at 4
  (3 at 24 to 31 threads, 4 from 32). Workers above the minimum of 2 come out of
  the `HIGH_PRIORITY` share, above its floor of 4, so the thread count the frame
  pools compete with does not grow and no OS thread priority is changed. (The
  Unix `SetThreadPriority` uses `SCHED_FIFO`, so it cannot lower a thread's
  priority portably.)
- The cap bounds peak RAM. One conversion holds the decoded source, the basisu
  copies, the filtered mip and, when alpha is opacity, a float premultiplied
  copy, plus the block scratch and encoded chain: about 17 bytes per texel for an
  opaque image and up to about 37 for an alpha-weighted one. A 2048 x 2048
  texture takes about 70 MB, or up to 155 MB. Four of them at once stay under
  650 MB. Four 4096 x 4096 conversions take about 1.1 GB, or up to 2.5 GB when
  all are alpha-weighted. Memory is not scaled up with the core count.
- A conversion that has not finished when the process stops is redone on a later
  run. Textures that are not cooked yet load raw, so a cold cache is filled over
  the first runs; Release builds cook several times faster than Debug.

`Kernel::shutdown` calls `ImageTools::DDSCache::CancelWrites()` before it
drains the task pools. `DDSCache::Write` then returns `WriteStatus::CANCELLED`
without generating, or discards the temporary file of a running conversion, so
a cancelled entry is never published, no `.tmp` file is left behind, and the
entry is converted again on a later run. Conversions set
`CompressionSettings::_stop` to `DDSCache::WritesCancelled`, and
`CompressMipChain` polls it before each level and between batches of
`Config::TextureCache::ENCODE_BATCH_BLOCKS` blocks, so a running encode stops
within one batch. Conversions that are still queued return `CANCELLED` as soon
as a worker takes them. The shutdown budget is therefore at most one in-flight
conversion step per conversion worker: an STB decode, one mip level, one encode
batch or the file write. It does not depend on how many conversions are queued.
A scene switch does not cancel anything: queued conversions keep filling the
cache for later loads, and nothing waits for them.
`ImageTools::OnStartup` re-enables writes.

Texture caches live in the lowercase `Cache/texturedata` root.
`cache.version` records `Config::TextureCache::VERSION` from
`Source/EngineConfig.h`; startup clears cache files when the stamp is missing or
stale, preserves `.keep` marker files, then writes the stamp atomically. DDS,
uncompressed texture and alpha-metadata identities also include this version,
so entries from an older version cannot be reused if cleanup fails. Bump it when
cached data changes encoding or existing caches must be regenerated. Old
`Cache/TextureData_v<N>` folders are not read and may be deleted by hand.
Build cache folders with `ImageTools::DDSCache::CacheDirectory`: it maps
absolute and `..` source directories to lowercase keys inside the cache root,
so no cache file is written beside its source.

All layers in a file-backed texture must have compatible formats, dimensions,
and mip chains. Read-only manual chains allocate only supplied levels.
Compressed images cannot use automatic GPU mip generation, so do not expose
uninitialized mip levels. Upload sizes are measured in bytes.

Texture creation proceeds through decode/load, format and mip selection,
`prepareTextureData()`, backend upload, and final submission. OpenGL uses
immutable storage and direct uploads. Vulkan uses image allocations, staging
buffers, copies, and explicit layout transitions. Render-target attachments
never upload texels, so `Texture::createWithData()` creates and transitions
them without building a CPU `ImageData` of the full image. See [GPU resources](gpu-resources.md)
for backend memory and lifetime rules, and [Threading](threading.md) for
background cache work.

## Cooking (planned)

Status: **planned**. This section is the contract for [the cooked assets plan](../plans/cooked-assets-plan.md). The decisions are [ADR 0010](../decisions/0010-cooked-assets.md) (cooked assets) and [ADR 0011](../decisions/0011-gltf-asset-conventions.md) (glTF conventions). Each part is marked implemented as its PR lands.

### Rules

Status: **implemented** by [plan PR-1](../plans/cooked-assets-plan.md#pr-1-cache-identity-and-cache-off-means-recook), except that authored `.dds` files still load as authored and bad sources have no placeholder yet.

- The runtime uses only cooked data. A source image, mesh or shader file is only ever an input to a cook.
- A `debug.cache` switch that is off (`enabled`, `geometry`, `vegetation`, `shaders`, `textureDDS`) means **recook on every load**: cook, write the cache, use the result. It never means "use the source".
- A cache key covers the cook settings, the profile version and the identity of every source the entry was built from (path and content hash). `DDSCacheFileName` gains the source hash and the profile; the geometry, animation and vegetation caches gain a source hash in their headers.
- Missing or broken sources, and mappings that do not fit, cook to an obvious placeholder and log once.

### Texture profiles

A profile names the engine's internal layout for one texture role. Shaders read that layout without checking it. The profile carries a version that is part of the cache key.

The profile belongs to the texture descriptor, not to the `TextureSlot`, because slots are reused with other layouts: terrain keeps its splat map in `OPACITY`, albedo with roughness in alpha in `UNIT0` and height in `METALNESS`, and Sky reads `.r` and `.b` of the weather texture in `HEIGHTMAP`. `ImageTools::ImportOptions` has no default profile, so every place that creates a texture must name one.

| Profile | Channels | Colour space | Format |
|---|---|---|---|
| Base colour | RGB colour, A opacity | sRGB | BC7 |
| Normal | RGB tangent-space normal, +Y up; A unused | Linear | BC7 |
| Occlusion, roughness, metalness (packed) | R occlusion, G roughness, B metalness (glTF order) | Linear | BC7 |
| Single channel (occlusion, roughness, metalness, opacity, height) | R | Linear | BC4 |
| Emissive | RGB | sRGB | BC7 |
| Data | As authored | Linear | BC7 |
| Uncompressed data (heightfields, weather and noise volumes, HDR) | As authored, at the source's precision, for example R16 or R16F | Linear | Uncompressed; mips as the descriptor declares |

The packed layout swaps G and B relative to today's `getTextureOMR`, which reads G as metalness and B as roughness. The shader and the profile change in the same PR.

### Channel mappings

- A mapping fills each output channel of a profile from a source file, a source channel and an optional inversion (`1 - x`). Inversion turns gloss into roughness and DirectX-convention normal maps (-Y up) into the profile's +Y up.
- Several output channels may come from one source file; it is decoded once per cook.
- A source that already has the profile's layout and format is copied through without re-encoding. This covers authored `.dds` files that match.
- Default mappings come from the Assimp texture role in `DVDConverter.cpp`, using glTF's definitions:

| Assimp source | Default mapping |
|---|---|
| `AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_METALLICROUGHNESS_TEXTURE` | Packed profile: G roughness from G, B metalness from B. glTF leaves R of this texture undefined, so R occlusion comes from R of the glTF `occlusionTexture` when present, otherwise 1. |
| `aiTextureType_LIGHTMAP` (Assimp's role for the glTF `occlusionTexture`) | Feeds R of the packed profile for glTF sources; single-channel occlusion otherwise |
| `aiTextureType_METALNESS`, `DIFFUSE_ROUGHNESS`, `AMBIENT_OCCLUSION` as separate files | Single-channel profiles from R. When all three exist, they can be cooked into the packed profile instead. |
| `aiTextureType_NORMALS`, `NORMAL_CAMERA` | Normal profile, +Y up |
| `aiTextureType_BASE_COLOR`, `DIFFUSE` | Base colour profile |
| `aiTextureType_EMISSIVE` | Emissive profile |
| `aiTextureType_OPACITY` | Single channel from R |
| `aiTextureType_SPECULAR` | Data profile, as today |
| `aiTextureType_DISPLACEMENT` | Single channel (height) from R |
| `aiTextureType_HEIGHT` | Single channel (height) from R when a `NORMALS` or `NORMAL_CAMERA` texture also exists. Otherwise it is the normal map and uses the normal profile, because OBJ `map_bump` arrives as `HEIGHT` (`assets/models/cylinder.mtl`). |

- Material XML and the editor can override any mapping, for custom packs from other tools.

### Source bit depth and DDS

- 16-bit and HDR sources are converted to the profile's format. Sources that need their precision, such as the terrain heightfield, use the uncompressed data profile.
- Single-channel 16-bit sources such as height cook to BC4 from their 16-bit values. Today the cook decodes to 8-bit RGBA (`stbi_load` with `STBI_rgb_alpha`) and `CompressMipChain` takes RGBA8 only, so the cooker gains a 16-bit single-channel input path.
- Authored `.dds` files go through the same rules: copied through when they match the profile, decoded and recooked otherwise.

### Background cooking and recooks

- A first load that needs a cook starts it on the task pool. Until the compressed result is ready, the texture uses the **processed** but uncompressed data, with the profile's layout already applied. It never uses the raw source.
- Loaded textures and meshes register their source files with `FileWatcherManager`, as shaders and scripts already do. A change queues a background recook. The cooked result replaces the live resource at frame start or frame end, never during the scene update ([Scene loading](scene-loading.md#frame-phases)).
- Watching runs only in editor builds (`Config::Build::IS_EDITOR_BUILD`), for assets and for the existing shader, script and locale watchers.
- Shipping builds load cooked entries only and never cook. A headless cook mode builds those entries offline ([plan PR-4](../plans/cooked-assets-plan.md#pr-4-offline-cooking)).

### Budgets

- No per-frame CPU or GPU cost. Cooking runs on the task pool.
- Memory: a texture uses the uncompressed processed data only until its cook finishes, then the BC7 or BC4 result. The interim is freed after the swap.
- A watcher costs one `FileWatcherManager` registration per source directory, not per file.

## Terrain material data

`TerrainDescriptor` supplies terrain texture layers, tile factors, and
vegetation inputs. `Terrain::load()` turns this data into the material and
shader inputs used by terrain chunks. Keep descriptor parsing, generated
shader data, and cache identity in sync when changing these inputs.

`terrainSplatting.frag` treats splat channels as material weights, not opacity
overlays. Albedo, roughness, and encoded normals use weighted sums normalized
by the total weight across all layers before normals are decoded. Normalizing
the weights also handles quantization in the blend maps. An all-zero mask
produces black albedo, zero roughness, and a neutral tangent-space normal.

Terrain switches to its underwater surface through `GetWaterDetails` in
`assets/shaders/glsl/common/waterData.cmn`, using the water bodies in `dvd_waterEntities`
(`WaterBodyData`, filled by `WaterPlane::extractWaterBodyData`). The blend
matches the water volume used by `IsUnderWater` and `PointInsideWater`: inside a
body's footprint, from its bottom (`positionW.y - extents.y`) up to its surface
(`positionW.y`), terrain is fully underwater. Two soft bands sit outside that
volume. A wet shore band fades out over the shoreline width above the
surface, and a band of the same width fades out below the bottom. The underwater
albedo fades from shallow sand to deep caustics over the body's depth, capped at
the shallow-fade distance. Where bodies overlap, the blend takes the
largest body blend, and the shallow factor takes the smallest body factor after
weighting each by its body's blend, so the result stays continuous across band
edges. The curves and this per-body step (`UNDERWATER_ACCUMULATE_BODY`) live in
`assets/shaders/glsl/common/underwaterBlend.cmn`, a macro-only header that
`Source/UnitTests/Test-Engine/WaterTests.cpp` also includes. The tests mirror
only the footprint test.

Tuning lives in data. The terrain descriptor serializes `underwaterShorelineWidth`
(default 0.75 m), `underwaterShallowFade` (default 20 m), and `underwaterTileScale`,
and the terrain editor exposes all three. `Terrain::prepareRender` pushes them as
`dvd_underwaterShorelineWidth`, `dvd_underwaterShallowFade`, and
`dvd_underwaterTileScale`. Each water plane also owns a `shorelineWidth` (default
0.75 m), packed into `WaterBodyData._extents.w`. `GetWaterDetails` uses that
per-body width when it is greater than zero, otherwise the terrain uniform.
Changing a water plane's shoreline width marks the scene's water-body slots dirty
so the UBO refreshes.

Budget: `GetWaterDetails` runs once per terrain fragment per pass. It adds no
GPU memory, textures, or varyings beyond the three terrain uniforms above, and
costs a few ALU operations per water body in `GLOBAL_WATER_BODIES_COUNT`, with an
early exit outside each footprint.

Terrain normal sampling corrects each mirrored anti-tiling sample's encoded
X/Y components before blending. Albedo samples remain unchanged. The base
surface normal comes from heightmap central differences per pixel (`getNormal()`
in `terrainUtils.cmn`), not from the tessellated triangle, so lighting does not
facet where distant terrain is coarsely tessellated. The tangent follows the
position and UV derivatives in view space, orthogonalized against that normal,
preserving the UV handedness without switching reference axes on steep slopes.

## Terrain tessellation

`terrainTess.glsl` sizes tessellation by projected edge length against
`dvd_tessTriangleWidth`. The main view uses
`TessellationParams::tessellatedTriangleWidth` in screen pixels. Shadow passes
use `TessellationParams::shadowTessellatedTriangleWidth` in shadow-map texels,
so terrain casters stay close to the receiving surface in wide cascades.
Both widths are editor-serialised scene data (WarScene:
`Projects/Games/Scenes/WarScene/nodes/ROOT_Terrain.xml`). Changing the shadow
width from the editor bumps `SceneGraph::invalidateWorldAO()` and enqueues a
static-caster volume change through `SceneGraph::invalidateShadowBounds()` so
the CSM cache regenerates even when the camera and lights are still.

Every pass also caps tessellation at two vertices per heightmap texel
(`TERRAIN_HEIGHTMAP_TESS_LIMIT` in `terrainTessellation.cmn`). That factor is an
algorithmic Nyquist-style bound on displacement detail, not a quality slider;
finer levels add no heightmap detail. The limit is linear in edge length, so
patches on both sides of a tile ring border agree and no cracks appear. Where
both the main view and a shadow cascade reach the cap, they produce identical
terrain geometry.

### Budget and scaling

Target: keep the feature inside the engine's 16.66 ms frame budget on every
Vulkan 1.4 GPU. The static CSM cache (enabled in `XML/config.xml`) skips static
terrain between cascade invalidations, so warm-cache frames do not show the
finer shadow tessellation. Budget the rebuild path, not the warm-cache median.

WarScene Vulkan Release PerfMode on an AMD Radeon RX 9070 XT, comparing master
(shadow width 32, `MAX_TESS_LEVEL 16`) to this change (width 8, cap 64, heightmap
limit). Metric: `[PerfMetrics] gpuMS` on frames where `SHADOW` stage draws are
non-zero (cascade rebuild / static-cache miss):

| | warm cache (`SHADOW` draws 0) | rebuild (`SHADOW` draws 43) |
|---|---|---|
| master | ~10.8–11.2 ms | ~11.2–12.3 ms |
| this change | ~11.0–11.2 ms | ~13.9–14.4 ms |

Rebuild frames cost about +2–3 ms on this GPU and stay under 16.66 ms. Warm-cache
frames stay within noise of master. No extra VRAM: tessellation emits transient
geometry; shadow-map resolutions are unchanged. The four extra heightmap taps
for per-pixel normals sit on the DISPLAY path; PrePass and MainPass GPU scopes
stayed within noise of master in the same runs.

Scale down on slower GPUs by raising `shadowTessellatedTriangleWidth` in scene
data (coarser shadow-map triangles). Scale up by lowering it. Do not raise the
heightmap vertex-per-texel cap; it is already at full displacement detail.
Re-check rebuild-frame `gpuMS` before lowering the WarScene width below 8.

### Capture comparison

WarScene’s default day/night cycle is off (`timeFactor` 24, `enabled="false"`),
so sun lighting is fixed across runs. Per-run noise still comes from unseeded
random point/spot light colours in `WarScene.cpp` and from vegetation wind.
When comparing terrain captures, crop to far terrain slopes and ignore sky,
vegetation, and dynamic lights. Within that crop, accept facet-removal
improvement with a qualitative tolerance, but still reject shadow acne, tile-ring
cracks, and other terrain-geometry defects the tessellation change can introduce.
Do not treat day/night as a noise source while it remains disabled.

Terrain chunks initialize vegetation through indexed parallel work. Chunk tasks
must own stable input data and write only their assigned chunk. The terrain
resource owns the vegetation instances and releases them before releasing
shared resources they reference.

Terrain and vegetation currently use world-space instance data. Do not assume a
terrain transform also transforms its generated vegetation. Check the owning
subsystem before changing that contract.
