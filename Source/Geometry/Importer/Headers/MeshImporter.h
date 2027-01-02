/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_MESH_IMPORTER_H_
#define DVD_MESH_IMPORTER_H_

#include "Core/Headers/ByteBuffer.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Material/Headers/UVTransform.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Geometry/Shapes/Headers/Mesh.h"

namespace Divide {
    enum class GeometryFormat : U8
    {
        _3DS = 0, //Studio max format
        ASE, //ASCII Scene Export. Old Unreal format
        FBX,
        MD2,
        MD5,
        OBJ,
        X, //DirectX format
        DAE, //Collada
        GLTF,
        DVD_ANIM,
        DVD_GEOM,
        COUNT
    };

    GeometryFormat GetGeometryFormatForExtension(const char* extension) noexcept;

    const char* const g_geometryExtensions[] = {
        "3ds", "ase", "fbx", "md2", "md5mesh", "obj", "x", "dae", "gltf", "glb", "DVDAnim", "DVDGeom"
    };

    class PlatformContext;
    class ByteBuffer;
    class VertexBuffer;
    namespace Import {
        constexpr U8 MAX_LOD_LEVELS = 4;
        struct GeometryCacheVersionBump
        {
            U16 _version;
            const char* _change;
        };

        /// Every geometry cache version ever merged, oldest first. To bump the version, append one line with the next
        /// number. Two branches that bump in parallel append at the same place, so git reports a conflict and the later
        /// branch renumbers instead of reusing a version with a different layout.
        constexpr GeometryCacheVersionBump GEOMETRY_CACHE_VERSION_HISTORY[] =
        {
            {  1u, "Initial geometry cache" },
            {  4u, "#49: GLSL rendering and cross-backend integration" },
            {  5u, "Cache write fixes" },
            {  6u, "#166: source content hashes in the cache identity (#176 and #178 also used 6)" },
            {  7u, "#166: review fixes" },
            {  8u, "#180: merge of #166 and #178" },
            {  9u, "#180 and #183: per-axis texture wrap modes, merge of #176" },
            { 10u, "#183: glTF sampler filters, material factors, alpha cutoff and vertex colours" },
            { 11u, "#183: merge of #180" },
            { 12u, "#183: per-axis glTF texture wrap modes" },
            { 13u, "glTF second UV set and per-texture transforms" },
            { 14u, "#184: merge of #183" },
            { 15u, "#184: CodeRabbit fixes for UV sets, transforms, and cache markers" },
            { 16u, "#184: merge of #183 with #185's legacy material conversion" },
            { 18u, "glTF KHR_materials_specular and KHR_materials_ior factors (17 is #191's transmission)" },
            { 19u, "#183: skin imported vertices before generating tangents (20 is a local integration build, 21 is #191)" },
            { 22u, "#187: merge of #183's skinning fix" },
            { 23u, "#183: CodeRabbit fixes for glTF alpha, tangents and UV transforms (24 is #191)" },
            { 25u, "#187: merge of #183's CodeRabbit fixes" },
            { 26u, "#183: merge of master's #166 cooked assets and #229 tree materials" },
            { 28u, "#187: merge of #183's cache version 26 (27 is #191)" },
            { 29u, "#328: give tangent-less submeshes the default tangent (master)" },
            { 30u, "#187: merge of master's #328 (default tangent)" },
            { 31u, "#191: glTF KHR_materials_transmission factor and blend fallback" },
            { 33u, "Matrix skinning for bind poses that scale, shear or mirror (32 is the POM branch's)" },
            { 35u, "Dual-quaternion padding for posed skin bounds (34 is the POM branch's)" },
            { 36u, "Select occlusion mapping for displacement and separate relief depth from bump strength" },
        };

        /// The newest entry of GEOMETRY_CACHE_VERSION_HISTORY. Bump it by appending an entry there.
        constexpr U16 GEOMETRY_CACHE_VERSION = std::rbegin( GEOMETRY_CACHE_VERSION_HISTORY )->_version;

        [[nodiscard]] constexpr bool IsStrictlyIncreasing( const std::span<const GeometryCacheVersionBump> history ) noexcept
        {
            for ( size_t i = 1u; i < history.size(); ++i )
            {
                if ( history[i]._version <= history[i - 1u]._version )
                {
                    return false;
                }
            }
            return true;
        }

        static_assert( IsStrictlyIncreasing( GEOMETRY_CACHE_VERSION_HISTORY ), "Geometry cache versions must strictly increase: renumber the entry a merge brought in" );
        /// UV sets a texture can sample: glTF TEXCOORD_0 and TEXCOORD_1
        constexpr U8 MAX_UV_SETS = Material::MAX_UV_SETS;

        namespace detail
        {
            /// Smallest on-disk AnimEvaluator (empty name, zero channels)
            [[nodiscard]] size_t MinimumAnimationRecordBytes();
            /// True when animationCount empty clips, or each clip can fit in the remaining .DVDAnim payload
            [[nodiscard]] bool AnimationCountFitsRemainingPayload( size_t animationCount, size_t payloadRemaining ) noexcept;
        }

        /// How a material's alpha is drawn. Formats that do not say leave it to the material, which reads its colour and textures.
        enum class AlphaMode : U8
        {
            FROM_CONTENT = 0, ///< The model does not say
            SOLID,            ///< glTF OPAQUE: alpha is ignored
            CUTOUT,           ///< glTF MASK: a depth-writing cutout
            BLENDED,          ///< glTF BLEND: blended over what is behind it
            COUNT
        };

        struct TextureEntry {
            bool serialize(ByteBuffer& dataOut) const;
            bool deserialize(ByteBuffer& dataIn);

            PROPERTY_RW(Str<256>, textureName);
            PROPERTY_RW(ResourcePath, texturePath);

            // Only Albedo/Diffuse should be sRGB
            // Normals, specular, etc should be in linear space
            PROPERTY_RW(bool, srgb, false);
            PROPERTY_RW(bool, isNormalMap, false);
            PROPERTY_RW(bool, alphaForTransparency, false);
            PROPERTY_RW(TextureWrap, wrapU, TextureWrap::REPEAT);
            PROPERTY_RW(TextureWrap, wrapV, TextureWrap::REPEAT);
            PROPERTY_RW(TextureWrap, wrapW, TextureWrap::REPEAT);
            PROPERTY_RW(TextureFilter, minFilter, TextureFilter::LINEAR);
            PROPERTY_RW(TextureFilter, magFilter, TextureFilter::LINEAR);
            PROPERTY_RW(TextureMipSampling, mipSampling, TextureMipSampling::LINEAR);
            PROPERTY_RW(TextureOperation, operation, TextureOperation::NONE);
            PROPERTY_RW(UVTransform, uvTransform);
            /// The UV set the texture samples (glTF texCoord)
            PROPERTY_RW(U8, uvSet, 0u);
        };

        /// glTF sampler filters are OpenGL enum values. An unknown value returns false and leaves the outputs unchanged.
        [[nodiscard]] constexpr bool GLTFMinFilter( const I32 glFilter, TextureFilter& filterOut, TextureMipSampling& mipOut ) noexcept
        {
            switch ( glFilter )
            {
                case 9728: filterOut = TextureFilter::NEAREST; mipOut = TextureMipSampling::NONE;    return true; // NEAREST
                case 9729: filterOut = TextureFilter::LINEAR;  mipOut = TextureMipSampling::NONE;    return true; // LINEAR
                case 9984: filterOut = TextureFilter::NEAREST; mipOut = TextureMipSampling::NEAREST; return true; // NEAREST_MIPMAP_NEAREST
                case 9985: filterOut = TextureFilter::LINEAR;  mipOut = TextureMipSampling::NEAREST; return true; // LINEAR_MIPMAP_NEAREST
                case 9986: filterOut = TextureFilter::NEAREST; mipOut = TextureMipSampling::LINEAR;  return true; // NEAREST_MIPMAP_LINEAR
                case 9987: filterOut = TextureFilter::LINEAR;  mipOut = TextureMipSampling::LINEAR;  return true; // LINEAR_MIPMAP_LINEAR
                default: break;
            }
            return false;
        }

        [[nodiscard]] constexpr bool GLTFMagFilter( const I32 glFilter, TextureFilter& filterOut ) noexcept
        {
            switch ( glFilter )
            {
                case 9728: filterOut = TextureFilter::NEAREST; return true;
                case 9729: filterOut = TextureFilter::LINEAR;  return true;
                default: break;
            }
            return false;
        }

        /// Anisotropic filtering blends texels, so a sampler that asks for nearest filtering in either direction does not use it.
        [[nodiscard]] constexpr bool UsesAnisotropy( const TextureFilter minFilter, const TextureFilter magFilter ) noexcept
        {
            return minFilter == TextureFilter::LINEAR && magFilter == TextureFilter::LINEAR;
        }

        struct MaterialData {
            bool serialize(ByteBuffer& dataOut) const;
            bool deserialize(ByteBuffer& dataIn);

            using SpecularGlossiness = float2;

            PROPERTY_RW(bool, ignoreTexDiffuseAlpha, false);
            PROPERTY_RW(bool, doubleSided, true);
            PROPERTY_RW(AlphaMode, alphaMode, AlphaMode::FROM_CONTENT);
            /// Index of the material in its model: names repeat inside a model, indices do not
            PROPERTY_RW(U16, index, 0u);
            PROPERTY_RW(Str<128>, name);
            PROPERTY_RW(ShadingMode, shadingMode, ShadingMode::FLAT);
            PROPERTY_RW(BumpMethod,  bumpMethod, BumpMethod::NONE);

            PROPERTY_RW(FColour4, baseColour, DefaultColours::WHITE);
            PROPERTY_RW(FColour3, emissive, DefaultColours::BLACK);
            PROPERTY_RW(FColour3, ambient, DefaultColours::BLACK);
            /// Specular-glossiness F0. Unused by the other shading modes.
            PROPERTY_RW(FColour3, specular, DefaultColours::BLACK);
            /// glTF KHR_materials_specular colour factor. It may exceed 1: the F0 formula clamps the product, not the colour
            PROPERTY_RW(FColour3, dielectricSpecularColour, FColour3(1.f, 1.f, 1.f));
            /// glTF KHR_materials_specular strength factor: scales the dielectric F0 and F90
            PROPERTY_RW(F32, dielectricSpecularFactor, 1.0f);
            /// glTF KHR_materials_ior. 1.5 gives the dielectric F0 of 0.04 every other material uses
            PROPERTY_RW(F32, ior, 1.5f);
            PROPERTY_RW(SpecularGlossiness, specGloss);
            PROPERTY_RW(F32, metallic, 0.0f);
            PROPERTY_RW(F32, roughness, 1.0f);
            PROPERTY_RW(F32, parallaxFactor, 0.05f);
            PROPERTY_RW(F32, normalScale, 1.0f);
            PROPERTY_RW(F32, occlusionStrength, 1.0f);
            PROPERTY_RW(F32, alphaCutoff, Config::ALPHA_DISCARD_THRESHOLD);
            /// KHR_materials_transmission factor, as authored
            PROPERTY_RW(F32, transmission, 0.f);
            std::array<TextureEntry, to_base(TextureSlot::COUNT)> _textures;
        };

        /// True when the opacity map is the albedo image under the same wrap modes, UV set and UV transform, so the albedo's alpha channel can replace it.
        /// The caller must still confirm the loaded albedo texture has an alpha channel with transparency (AlbedoAlphaCanReplaceOpacity).
        [[nodiscard]] bool OpacityRepeatsAlbedo(const MaterialData& material) noexcept;
        /// True when a loaded albedo of this base format, block-compressed included, carries alpha the material reads as opacity.
        [[nodiscard]] bool AlbedoAlphaCanReplaceOpacity(GFXImageFormat albedoBaseFormat, bool albedoHasTransparency) noexcept;

        /// The emissive colour of an imported material. The shader multiplies an emissive texture by it.
        /// glTF states the factor of its texture explicitly. Other formats often leave the colour black next to an
        /// emissive texture and mean the texture alone, so black counts as white for them.
        [[nodiscard]] inline FColour3 EmissiveFactor( const FColour3& colour, const F32 strength, const bool hasEmissiveTexture, const bool isGLTFMaterial ) noexcept
        {
            const bool isBlack = colour.r <= 0.f && colour.g <= 0.f && colour.b <= 0.f;
            const bool textureAlone = hasEmissiveTexture && !isGLTFMaterial && isBlack;
            return ( textureAlone ? FColour3{ 1.f } : colour ) * strength;
        }

        /// True when a texture of the material samples the given UV set
        [[nodiscard]] inline bool SamplesUVSet( const MaterialData& material, const U8 uvSet ) noexcept
        {
            return std::ranges::any_of( material._textures, [uvSet]( const TextureEntry& texture )
            {
                return !texture.textureName().empty() && texture.uvSet() == uvSet;
            } );
        }

        struct SubMeshVertex
        {
            float3 position = {0.f, 0.f, 0.f };
            float3 normal = {0.f, 0.f, 0.f };
            float4 tangent = { 0.f, 0.f, 0.f, 0.f };
            /// Multiplies the base colour (glTF COLOR_0). White when the mesh has no colours
            FColour4 colour = { 1.f, 1.f, 1.f, 1.f };
            float3 texcoord = { 0.f, 0.f, 0.f };
            /// glTF TEXCOORD_1. Imported only when a texture of the submesh samples it
            float2 texcoord1 = { 0.f, 0.f };
            float4 weights = {0.f, 0.f, 0.f, 0.f};
            vec4<U8> indices = {0u, 0u, 0u, 0u};
            U8 weightCount = 0u;
        };

        struct SubMeshData
        {
            using Vertex = SubMeshVertex;

            bool serialize(ByteBuffer& dataOut) const;
            bool deserialize(ByteBuffer& dataIn);

            MaterialData _material;
            vector<uint3> _triangles[MAX_LOD_LEVELS];
            vector<U32> _indices[MAX_LOD_LEVELS];
            PROPERTY_RW(Str<64>, name);
            vector<Vertex> _vertices;

            float3 _minPos{};
            float3 _maxPos{};
            U32 _index{0u};
            std::array<U16, MAX_LOD_LEVELS> _partitionIDs{};
            AttributeFlags _useAttribute{};
            U8 _lodCount{0u};
            U8 _boneCount{0u};
        };

        [[nodiscard]] ResourceDescriptor<SubMesh> SubMeshDescriptor( const SubMeshData& data,
                                                                     U64 ownerHash,
                                                                     U8 boneCount );

        struct ImportData
        {
            ImportData(ResourcePath modelPath, const std::string_view modelName) noexcept
                : _modelName(modelName)
                , _modelPath(MOV(modelPath))
            {
            }

            bool saveToFile(PlatformContext& context, const ResourcePath& path, std::string_view fileName);
            bool loadFromFile(PlatformContext& context, const ResourcePath& path, std::string_view fileName);
            /// Combined content hash of every file the importer opened. False when any of them cannot be read
            [[nodiscard]] bool hashSourceFiles( U64& hashOut ) const;

            PROPERTY_RW(Str<256>, modelName);
            Divide::MeshNodeData _nodeData;
            PROPERTY_RW(ResourcePath, modelPath);
            string _cacheName;
            /// Read from the import settings at every load; tags do not change geometry, so they are not cached
            Animation::HitVolumeTable _hitVolumes;
            vector<SubMeshData> _subMeshData;
            /// Every file the importer opened, relative to the model directory
            vector<string> _sourceFiles;
            /// Hash each `_sourceFiles` entry had during a cold import (zero when missing). Not stored in the cache
            vector<U64> _sourceFileHashes;
            /// Animation cache that matched the geometry cache, positioned after its header. Kept in memory so a
            /// concurrent recook that removes or replaces the .DVDAnim file cannot abort or mismatch the load.
            ByteBuffer _animationCache;
            vector<std::unique_ptr<AnimEvaluator>> _animations;
            Bone_uptr _skeleton = nullptr;
            VertexBuffer_uptr _vertexBuffer = nullptr;
            size_t _animationCount{0u};
            U64 _sourceHash{0u};
            float3 _importRotationDegrees{0.f};
            F32 _importScale{1.f};
            // Was it loaded from file, or just created?
            PROPERTY_RW(bool, loadedFromFile, false);
            PROPERTY_RW(bool, fromFile, false);
            /// Fresh imports publish a .DVDAnim only when the matching .DVDGeom write
            /// succeeded. A failed geometry write must not leave a new animation cache
            /// beside an older readable geometry file.
            bool _publishAnimationCache{true};
            bool _useDualQuatAnimation{true};
        };

        /// The alpha mode a glTF material states: "MASK", "BLEND", anything else is opaque
        [[nodiscard]] AlphaMode AlphaModeFromGLTF( std::string_view alphaMode ) noexcept;

        /// Geometry and animation caches sit in one flat folder. The stem is a fixed-length digest of the
        /// source cache key so nested paths stay distinct without exceeding filesystem name limits.
        [[nodiscard]] string FlatGeometryCacheFileName( const ImportData& data );

        /// On-disk `DVDGeom` header version from `MeshImporter.cpp`. Tests and callers that write cache
        /// fixtures must use this instead of a hard-coded constant.
        [[nodiscard]] U16 GeometryCacheByteBufferVersion() noexcept;

        /// True when `cacheLocation` holds a `DVDAnim` whose `DVDAnimId` header matches `data`'s model
        /// name, path, geometry cache byte-buffer version, and source hash.
        [[nodiscard]] bool AnimationCacheMatches( const ImportData& data, const ResourcePath& cacheLocation );
        /// Load the animation cache into `outBuffer`, validate the identity header, and leave the read
        /// cursor past that header so a successful buffer can feed `SceneAnimator::load` without a reread.
        [[nodiscard]] bool AnimationCacheMatches( const ImportData& data, const ResourcePath& cacheLocation, ByteBuffer& outBuffer );
    };

    FWD_DECLARE_MANAGED_CLASS(Material);

    namespace Attorney
    {
        class MeshImporterTestAccess;
    }

    class MeshImporter
    {
        friend class Attorney::MeshImporterTestAccess;

        public:
            static bool loadMesh( PlatformContext& context, ResourcePtr<Mesh> mesh );

#if defined(ENABLE_UNIT_TESTING)
            /// Test-only entry so MeshImportTests can exercise the persistence gate without a Mesh resource.
            class TestHooks
            {
              public:
                [[nodiscard]] static bool LoadMeshDataFromFile( PlatformContext& context, Import::ImportData& dataOut )
                {
                    return MeshImporter::loadMeshDataFromFile( context, dataOut );
                }
            };
#endif

        protected:
            static bool loadMeshDataFromFile( PlatformContext& context, Import::ImportData& dataOut, bool forceCold = false);
            /// Apply animations from a fresh import or from the .DVDAnim bytes a warm geometry hit validated into
            /// data._animationCache. Does not reopen the .DVDAnim file. A fresh import reads the vertices to size its skin bounds.
            [[nodiscard]] static bool loadAnimations( PlatformContext& context,
                                                      SceneAnimator& animator,
                                                      Import::ImportData& data,
                                                      std::span<const VertexBuffer::Vertex> vertices );
            /// The padding that dual-quaternion skinning needs around posed joint boxes in any baked frame. The animation cache keeps it.
            [[nodiscard]] static F32 measureSkinBoundsPadding( PlatformContext& context, const SceneAnimator& animator, std::span<const VertexBuffer::Vertex> vertices );
            static void buildSkinBounds( PlatformContext& context, const SceneAnimator& animator, std::span<const VertexBuffer::Vertex> vertices, const Import::SubMeshData& subMeshData, SubMesh& subMeshInOut );
            static void buildJointBounds(SceneAnimator& animator, const VertexBuffer& vertexBuffer, const Import::ImportData& importData);
            static Handle<Material> loadSubMeshMaterial(const Mesh& mesh, const Import::MaterialData& importData, bool loadedFromCache, SkinningMode skinningMode, std::atomic_uint& taskCounter);
    };

    namespace Attorney
    {
        class MeshImporterTestAccess
        {
          public:
            [[nodiscard]] static bool LoadAnimations( PlatformContext& context,
                                                      SceneAnimator& animator,
                                                      Import::ImportData& data,
                                                      const std::span<const VertexBuffer::Vertex> vertices = {} )
            {
                return Divide::MeshImporter::loadAnimations( context, animator, data, vertices );
            }
        };
    }

};  // namespace Divide

#endif //DVD_MESH_IMPORTER_H_
