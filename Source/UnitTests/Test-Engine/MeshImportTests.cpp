// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Animations/Headers/AnimationUtils.h"
#include "Geometry/Animations/Headers/Bone.h"
#include "Geometry/Animations/Headers/GreyboxCharacter.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Geometry/Animations/Headers/Skeleton.h"
#include "Geometry/Importer/Headers/CardLoD.h"
#include "Geometry/Importer/Headers/DVDConverter.h"
#include "Geometry/Importer/Headers/MeshImporter.h"
#include "Geometry/Material/Headers/LegacyMaterialConversion.h"
#include "UnitTests/Test-Engine/ConsoleScope.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Geometry/Shapes/Headers/Object3DTriangleList.h"
#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "Utility/Headers/XMLNode.h"

#include <assimp/GltfMaterial.h>
#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/texture.h>

#include <set>

namespace Divide
{
    TEST_CASE( "Retained animation cache loads after the DVDAnim file disappears", "[mesh_import]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        Animation::GreyboxCharacterDescriptor descriptor{};
        descriptor._clipCount = 2u;
        descriptor._jointCount = Animation::GreyboxCharacterDescriptor::MIN_JOINTS;
        Animation::GreyboxCharacter character = Animation::BuildGreyboxCharacter( descriptor );
        REQUIRE( character._clips.size() == 2u );
        REQUIRE( character._root != nullptr );

        Import::ImportData cookData{ Paths::g_modelsLocation, "anim-cache-retain-consume" };
        cookData._cacheName = "anim-cache-retain-consume-test";
        cookData._animationCount = character._clips.size();
        cookData._animations = MOV( character._clips );
        cookData._skeleton = MOV( character._root );
        cookData._sourceHash = 0x5eedu;
        cookData.fromFile( false );

        const string cacheFile = Util::StringFormat( "{}.DVDAnim", Import::FlatGeometryCacheFileName( cookData ).c_str() );

        {
            SceneAnimator writer{ false };
            REQUIRE( Attorney::MeshImporterTestAccess::LoadAnimations( context, writer, cookData ) );
            REQUIRE( writer.animations().size() == 2u );
            REQUIRE( writer.clips().size() == 2u );
        }

        Import::ImportData cachedData{ Paths::g_modelsLocation, "anim-cache-retain-consume" };
        cachedData._cacheName = cookData._cacheName;
        cachedData._animationCount = 2u;
        cachedData._sourceHash = cookData._sourceHash;
        cachedData.fromFile( true );

        // A warm geometry hit keeps the validated bytes, header already read, as ImportData::loadFromFile does
        REQUIRE( Import::AnimationCacheMatches( cachedData, Paths::g_geometryCacheLocation, cachedData._animationCache ) );
        REQUIRE_FALSE( cachedData._animationCache.bufferEmpty() );

        // Same cache file, but its header names another model or other sources
        Import::ImportData mismatchedData{ Paths::g_modelsLocation, "anim-cache-other-model" };
        mismatchedData._cacheName = cookData._cacheName;
        mismatchedData._sourceHash = cookData._sourceHash;
        CHECK_FALSE( Import::AnimationCacheMatches( mismatchedData, Paths::g_geometryCacheLocation ) );
        Import::ImportData staleSources{ Paths::g_modelsLocation, "anim-cache-retain-consume" };
        staleSources._cacheName = cookData._cacheName;
        staleSources._sourceHash = cookData._sourceHash + 1u;
        CHECK_FALSE( Import::AnimationCacheMatches( staleSources, Paths::g_geometryCacheLocation ) );

        const FileError removeError = deleteFile( Paths::g_geometryCacheLocation, cacheFile );
        REQUIRE( (removeError == FileError::NONE || removeError == FileError::FILE_NOT_FOUND) );

        // Production consume path must not reopen the missing .DVDAnim file.
        Import::ImportData missingProbe{ Paths::g_modelsLocation, "anim-cache-retain-consume" };
        missingProbe._cacheName = cookData._cacheName;
        missingProbe._sourceHash = cookData._sourceHash;
        CHECK_FALSE( Import::AnimationCacheMatches( missingProbe, Paths::g_geometryCacheLocation ) );

        SceneAnimator reader{ false };
        REQUIRE( Attorney::MeshImporterTestAccess::LoadAnimations( context, reader, cachedData ) );
        CHECK( reader.animations().size() == 2u );
        CHECK( reader.clips().size() == 2u );
        CHECK( reader.boneCount() > 0u );
    }

    TEST_CASE( "Failed geometry cache write skips animation cache publish", "[mesh_import]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        Animation::GreyboxCharacterDescriptor descriptor{};
        descriptor._clipCount = 1u;
        descriptor._jointCount = Animation::GreyboxCharacterDescriptor::MIN_JOINTS;
        Animation::GreyboxCharacter character = Animation::BuildGreyboxCharacter( descriptor );
        REQUIRE( character._clips.size() == 1u );
        REQUIRE( character._root != nullptr );

        Import::ImportData cookData{ Paths::g_modelsLocation, "anim-cache-skip-publish" };
        cookData._cacheName = "anim-cache-skip-publish-test";
        cookData._animationCount = character._clips.size();
        cookData._animations = MOV( character._clips );
        cookData._skeleton = MOV( character._root );
        cookData._sourceHash = 0x5eedu;
        cookData.fromFile( false );
        cookData._publishAnimationCache = false;

        const string cacheFile = Util::StringFormat( "{}.DVDAnim", Import::FlatGeometryCacheFileName( cookData ).c_str() );
        const FileError removeError = deleteFile( Paths::g_geometryCacheLocation, cacheFile );
        REQUIRE( (removeError == FileError::NONE || removeError == FileError::FILE_NOT_FOUND) );

        {
            SceneAnimator writer{ false };
            REQUIRE( Attorney::MeshImporterTestAccess::LoadAnimations( context, writer, cookData ) );
            REQUIRE( writer.animations().size() == 1u );
            REQUIRE( writer.clips().size() == 1u );
        }

        Import::ImportData probe{ Paths::g_modelsLocation, "anim-cache-skip-publish" };
        probe._cacheName = cookData._cacheName;
        probe._sourceHash = cookData._sourceHash;
        CHECK_FALSE( Import::AnimationCacheMatches( probe, Paths::g_geometryCacheLocation ) );
    }

    TEST_CASE( "An opacity map that repeats the albedo image defers to the albedo alpha", "[mesh_import]" )
    {
        Import::MaterialData material{};
        Import::TextureEntry& albedo = material._textures[to_base( TextureSlot::UNIT0 )];
        Import::TextureEntry& opacity = material._textures[to_base( TextureSlot::OPACITY )];

        albedo.textureName( "birch-leaf-diff.dds" );
        albedo.texturePath( ResourcePath{ "models" } );
        albedo.operation( TextureOperation::REPLACE );
        albedo.srgb( true );
        opacity = albedo;
        opacity.srgb( false );

        CHECK( Import::OpacityRepeatsAlbedo( material ) );

        SECTION( "a different image keeps its opacity map" )
        {
            opacity.textureName( "birch-leaf-mask.dds" );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "a different folder keeps its opacity map" )
        {
            opacity.texturePath( ResourcePath{ "textures" } );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "different wrap modes keep the opacity map" )
        {
            opacity.wrapV( TextureWrap::CLAMP_TO_EDGE );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "a different UV set keeps the opacity map" )
        {
            opacity.uvSet( 1u );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "a different UV transform keeps the opacity map" )
        {
            UVTransform scaled{};
            scaled._scale = { 2.f, 2.f };
            opacity.uvTransform( scaled );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "an ignored albedo alpha keeps the opacity map" )
        {
            material.ignoreTexDiffuseAlpha( true );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "a disabled albedo keeps the opacity map" )
        {
            albedo.operation( TextureOperation::NONE );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "a disabled opacity map is not replaced" )
        {
            opacity.operation( TextureOperation::NONE );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
        SECTION( "a material without an opacity map has nothing to replace" )
        {
            opacity = {};
            albedo.textureName( "" );
            CHECK_FALSE( Import::OpacityRepeatsAlbedo( material ) );
        }
    }

    TEST_CASE( "Only an albedo with an alpha channel and transparency replaces an opacity map", "[mesh_import]" )
    {
        for ( const GFXImageFormat format : { GFXImageFormat::RGBA, GFXImageFormat::BGRA, GFXImageFormat::BC1a,
                                              GFXImageFormat::BC2, GFXImageFormat::BC3, GFXImageFormat::BC7 } )
        {
            CAPTURE( to_base( format ) );
            CHECK( Import::AlbedoAlphaCanReplaceOpacity( format, true ) );
            CHECK_FALSE( Import::AlbedoAlphaCanReplaceOpacity( format, false ) );
        }

        for ( const GFXImageFormat format : { GFXImageFormat::RED, GFXImageFormat::RG, GFXImageFormat::RGB,
                                              GFXImageFormat::BC1, GFXImageFormat::BC4u, GFXImageFormat::BC5u } )
        {
            CAPTURE( to_base( format ) );
            CHECK_FALSE( Import::AlbedoAlphaCanReplaceOpacity( format, true ) );
        }
    }

    TEST_CASE( "Importer configuration preserves the high Assimp post-process flag", "[mesh_import]" )
    {
        Assimp::Importer importer;
        const U32 steps = DVDConverter::ConfigureImporter( importer );
        const U32 boundingBoxFlag = static_cast<U32>( aiProcess_GenBoundingBoxes );

        CHECK( (steps & boundingBoxFlag) == boundingBoxFlag );
    }

    TEST_CASE( "Triangle extraction respects partition offsets and triangle-list counts", "[mesh_import]" )
    {
        const vector<U32> indices{ 0u, 1u, 2u, 4u, 5u, 6u, 6u, 5u, 7u };
        vector<uint3> triangles;

        REQUIRE( Geometry::detail::ExtractTriangleList(indices,
                                                       3u,
                                                       6u,
                                                       8u,
                                                       PrimitiveTopology::TRIANGLES,
                                                       triangles) );
        REQUIRE( triangles.size() == 2u );
        CHECK( triangles[0] == uint3{ 4u, 5u, 6u } );
        CHECK( triangles[1] == uint3{ 6u, 5u, 7u } );
    }

    TEST_CASE( "Triangle-strip winding is relative to each partition and degenerate triangles are skipped", "[mesh_import]" )
    {
        const vector<U32> indices{ 0u, 1u, 2u, 3u, 4u, 5u, 5u, 6u, 7u };
        vector<uint3> triangles;

        REQUIRE( Geometry::detail::ExtractTriangleList(indices,
                                                       3u,
                                                       6u,
                                                       8u,
                                                       PrimitiveTopology::TRIANGLE_STRIP,
                                                       triangles) );
        REQUIRE( triangles.size() == 2u );
        CHECK( triangles[0] == uint3{ 3u, 4u, 5u } );
        CHECK( triangles[1] == uint3{ 5u, 7u, 6u } );
    }

    TEST_CASE( "Triangle extraction rejects invalid index ranges and vertex references", "[mesh_import]" )
    {
        const vector<U32> indices{ 0u, 1u, 2u, 0u, 1u, 9u };
        vector<uint3> triangles{ uint3{ 1u, 2u, 3u } };

        CHECK_FALSE( Geometry::detail::ExtractTriangleList(indices,
                                                          4u,
                                                          3u,
                                                          10u,
                                                          PrimitiveTopology::TRIANGLES,
                                                          triangles) );
        CHECK( triangles.empty() );

        CHECK_FALSE( Geometry::detail::ExtractTriangleList(indices,
                                                          3u,
                                                          3u,
                                                          8u,
                                                          PrimitiveTopology::TRIANGLES,
                                                          triangles) );
        CHECK( triangles.empty() );

        CHECK_FALSE( Geometry::detail::ExtractTriangleList(indices,
                                                          0u,
                                                          4u,
                                                          10u,
                                                          PrimitiveTopology::TRIANGLES,
                                                          triangles) );
        CHECK( triangles.empty() );
    }

    TEST_CASE( "The imported emissive colour is the factor of the emissive texture", "[mesh_import][materials]" )
    {
        const FColour3 black{ 0.f };
        const FColour3 tint{ 0.5f, 0.25f, 0.f };

        SECTION( "A glTF material keeps its authored factor, including black" )
        {
            CHECK( Import::EmissiveFactor( tint, 1.f, true, true ) == tint );
            CHECK( Import::EmissiveFactor( black, 1.f, true, true ) == black );
        }

        SECTION( "Other formats pair a texture with a black colour and still expect it to glow" )
        {
            CHECK( Import::EmissiveFactor( black, 1.f, true, false ) == FColour3{ 1.f } );
            CHECK( Import::EmissiveFactor( tint, 1.f, true, false ) == tint );
        }

        SECTION( "Without a texture the colour is the emission" )
        {
            CHECK( Import::EmissiveFactor( black, 1.f, false, false ) == black );
            CHECK( Import::EmissiveFactor( tint, 1.f, false, false ) == tint );
        }

        SECTION( "The strength scales the factor past one so the texture can bloom" )
        {
            CHECK( Import::EmissiveFactor( tint, 4.f, true, true ) == FColour3{ 2.f, 1.f, 0.f } );
            CHECK( Import::EmissiveFactor( black, 3.f, true, false ) == FColour3{ 3.f } );
        }
    }

    TEST_CASE( "glTF sampler filters map to engine filters and mip sampling", "[mesh_import][materials]" )
    {
        struct MinCase
        {
            I32 _gl;
            TextureFilter _filter;
            TextureMipSampling _mips;
        };
        constexpr std::array<MinCase, 6> minCases
        {
            MinCase{ 9728, TextureFilter::NEAREST, TextureMipSampling::NONE },
            MinCase{ 9729, TextureFilter::LINEAR,  TextureMipSampling::NONE },
            MinCase{ 9984, TextureFilter::NEAREST, TextureMipSampling::NEAREST },
            MinCase{ 9985, TextureFilter::LINEAR,  TextureMipSampling::NEAREST },
            MinCase{ 9986, TextureFilter::NEAREST, TextureMipSampling::LINEAR },
            MinCase{ 9987, TextureFilter::LINEAR,  TextureMipSampling::LINEAR },
        };
        for ( const MinCase& entry : minCases )
        {
            CAPTURE( entry._gl );
            TextureFilter filter = TextureFilter::COUNT;
            TextureMipSampling mips = TextureMipSampling::COUNT;
            REQUIRE( Import::GLTFMinFilter( entry._gl, filter, mips ) );
            CHECK( filter == entry._filter );
            CHECK( mips == entry._mips );
        }

        TextureFilter filter = TextureFilter::LINEAR;
        TextureMipSampling mips = TextureMipSampling::LINEAR;
        CHECK_FALSE( Import::GLTFMinFilter( 0, filter, mips ) );
        CHECK_FALSE( Import::GLTFMinFilter( 9730, filter, mips ) );
        CHECK( filter == TextureFilter::LINEAR );
        CHECK( mips == TextureMipSampling::LINEAR );

        REQUIRE( Import::GLTFMagFilter( 9728, filter ) );
        CHECK( filter == TextureFilter::NEAREST );
        REQUIRE( Import::GLTFMagFilter( 9729, filter ) );
        CHECK( filter == TextureFilter::LINEAR );
        CHECK_FALSE( Import::GLTFMagFilter( 9984, filter ) );
        CHECK( filter == TextureFilter::LINEAR );

        CHECK( Import::UsesAnisotropy( TextureFilter::LINEAR, TextureFilter::LINEAR ) );
        CHECK_FALSE( Import::UsesAnisotropy( TextureFilter::NEAREST, TextureFilter::LINEAR ) );
        CHECK_FALSE( Import::UsesAnisotropy( TextureFilter::LINEAR, TextureFilter::NEAREST ) );
    }

    TEST_CASE( "Texture wrap modes map per axis and leave an unset axis alone", "[mesh_import][materials]" )
    {
        TextureWrap wrap = TextureWrap::COUNT;
        REQUIRE( DVDConverter::detail::WrapModeFromAssimp( aiTextureMapMode_Wrap, wrap ) );
        CHECK( wrap == TextureWrap::REPEAT );
        REQUIRE( DVDConverter::detail::WrapModeFromAssimp( aiTextureMapMode_Clamp, wrap ) );
        CHECK( wrap == TextureWrap::CLAMP_TO_EDGE );
        REQUIRE( DVDConverter::detail::WrapModeFromAssimp( aiTextureMapMode_Mirror, wrap ) );
        CHECK( wrap == TextureWrap::MIRROR_REPEAT );
        REQUIRE( DVDConverter::detail::WrapModeFromAssimp( aiTextureMapMode_Decal, wrap ) );
        CHECK( wrap == TextureWrap::CLAMP_TO_EDGE );

        // aiMaterial::GetTexture leaves W untouched for a 2D texture: the importer's sentinel must not reset the other axes
        CHECK_FALSE( DVDConverter::detail::WrapModeFromAssimp( _aiTextureMapMode_Force32Bit, wrap ) );
        CHECK_FALSE( DVDConverter::detail::WrapModeFromAssimp( -1, wrap ) );
        CHECK( wrap == TextureWrap::CLAMP_TO_EDGE );
    }

    TEST_CASE( "Imported material factors and texture filters survive the geometry cache unchanged", "[mesh_import][materials][cooked_assets]" )
    {
        Import::MaterialData source{};
        source.normalScale( -3.5f );
        source.occlusionStrength( 1.25f );
        source.alphaCutoff( 0.f );
        source.dielectricSpecularColour( { 25.f, 13.276f, 0.f } );
        source.dielectricSpecularFactor( 0.f );
        source.ior( 2.42f );
        Import::TextureEntry& albedo = source._textures[to_base( TextureSlot::UNIT0 )];
        albedo.minFilter( TextureFilter::NEAREST );
        albedo.magFilter( TextureFilter::NEAREST );
        albedo.mipSampling( TextureMipSampling::NONE );

        ByteBuffer buffer;
        REQUIRE( source.serialize( buffer ) );
        Import::MaterialData loaded{};
        REQUIRE( loaded.deserialize( buffer ) );

        CHECK( loaded.normalScale() == -3.5f );
        CHECK( loaded.occlusionStrength() == 1.25f );
        CHECK( loaded.alphaCutoff() == 0.f );
        CHECK( loaded.dielectricSpecularColour() == FColour3{ 25.f, 13.276f, 0.f } );
        CHECK( loaded.dielectricSpecularFactor() == 0.f );
        CHECK( loaded.ior() == 2.42f );
        const Import::TextureEntry& loadedAlbedo = loaded._textures[to_base( TextureSlot::UNIT0 )];
        CHECK( loadedAlbedo.minFilter() == TextureFilter::NEAREST );
        CHECK( loadedAlbedo.magFilter() == TextureFilter::NEAREST );
        CHECK( loadedAlbedo.mipSampling() == TextureMipSampling::NONE );
        const Import::TextureEntry& loadedNormal = loaded._textures[to_base( TextureSlot::NORMALMAP )];
        CHECK( loadedNormal.minFilter() == TextureFilter::LINEAR );
        CHECK( loadedNormal.mipSampling() == TextureMipSampling::LINEAR );
    }

    TEST_CASE( "Vertex colours round to the nearest 16-bit value and clamp to the unit range", "[mesh_import]" )
    {
        using Colour = VertexBuffer::Colour;
        CHECK( VertexBuffer::PackColour( float4( 1.f, 1.f, 1.f, 1.f ) ) == Colour( U16_MAX ) );
        CHECK( VertexBuffer::PackColour( float4( 0.f, 0.5f, 0.25f, 0.75f ) ) == Colour( 0u, 32768u, 16384u, 49151u ) );
        CHECK( VertexBuffer::PackColour( float4( -1.f, 2.f, 1.f / 65535.f, 0.499f / 65535.f ) ) == Colour( 0u, U16_MAX, 1u, 0u ) );
        // 8-bit sources expand exactly
        CHECK( VertexBuffer::PackColour( float4( 128.f / 255.f, 1.f / 255.f, 0.f, 1.f ) ) == Colour( 128u * 257u, 257u, 0u, U16_MAX ) );
    }

    TEST_CASE( "Vertex colours land at their attribute offset without overwriting neighbouring attributes", "[mesh_import]" )
    {
        using Colour = VertexBuffer::Colour;
        using Vertex = VertexBuffer::Vertex;

        AttributeFlags used{};
        for ( const AttribLocation location : { AttribLocation::POSITION, AttribLocation::TEXCOORD, AttribLocation::NORMAL, AttribLocation::TANGENT,
                                                AttribLocation::COLOR, AttribLocation::BONE_WEIGHT, AttribLocation::BONE_INDICE } )
        {
            used[to_base( location )] = true;
        }

        Vertex vertex{};
        vertex._texcoord = { 0.25f, 0.75f };
        vertex._normal = 0.5f;
        vertex._tangent = -0.25f;
        vertex._weights = { 255u, 0u, 0u, 0u };
        vertex._indices = { 3u, 5u, 7u, 9u };
        const vector<Vertex> vertices( 2u, vertex );
        const vector<Colour> colours{ Colour{ 1u, 0x1234u, 0xABCDu, U16_MAX - 1u }, Colour{ U16_MAX } };

        const AttributeMap map = VertexBuffer::GenerateAttributeMap( used );
        const size_t stride = map._vertexBindings[0]._strideInBytes;
        const AttributeDescriptor& colourDesc = map._attributes[to_base( AttribLocation::COLOR )];
        CHECK( colourDesc._dataType == GFXDataFormat::UNSIGNED_SHORT );
        CHECK( colourDesc._normalized );
        CHECK( colourDesc._componentsPerElement == 4u );

        vector<Byte> bytes( stride * vertices.size() );
        REQUIRE( VertexBuffer::PackVertices( vertices, colours, {}, used, bytes.data(), bytes.size() ) );

        const auto readAt = [&bytes]<typename T>( const size_t offset, T& out )
        {
            REQUIRE( offset + sizeof( T ) <= bytes.size() );
            std::memcpy( &out, bytes.data() + offset, sizeof( T ) );
        };
        const auto offsetOf = [&map]( const AttribLocation location )
        {
            return map._attributes[to_base( location )]._strideInBytes;
        };

        for ( size_t i = 0u; i < vertices.size(); ++i )
        {
            CAPTURE( i );
            const size_t base = stride * i;
            Colour colourOut{};
            readAt( base + offsetOf( AttribLocation::COLOR ), colourOut );
            CHECK( colourOut == colours[i] );

            F32 tangentOut = 0.f;
            readAt( base + offsetOf( AttribLocation::TANGENT ), tangentOut );
            CHECK( tangentOut == vertex._tangent );

            vec4<U8> weightsOut{};
            readAt( base + offsetOf( AttribLocation::BONE_WEIGHT ), weightsOut );
            CHECK( weightsOut == vertex._weights );

            vec4<U8> indicesOut{};
            readAt( base + offsetOf( AttribLocation::BONE_INDICE ), indicesOut );
            CHECK( indicesOut == vertex._indices );
        }

        used[to_base( AttribLocation::COLOR )] = false;
        const AttributeMap withoutColour = VertexBuffer::GenerateAttributeMap( used );
        CHECK( withoutColour._vertexBindings[0]._strideInBytes + sizeof( Colour ) == stride );
    }

    TEST_CASE( "Every Assimp shading model has a shading mode, and only legacy models convert", "[mesh_import][materials]" )
    {
        for ( I32 model = aiShadingMode_Flat; model <= aiShadingMode_PBR_BRDF; ++model )
        {
            CAPTURE( model );
            ShadingMode mode = ShadingMode::COUNT;
            REQUIRE( DVDConverter::detail::AssimpShadingMode( model, mode ) );
            switch ( model )
            {
                case aiShadingMode_Flat:
                case aiShadingMode_NoShading:
                    CHECK( mode == ShadingMode::FLAT );
                    CHECK_FALSE( DVDConverter::detail::IsLegacyShadingModel( model ) );
                    break;
                case aiShadingMode_Toon:
                    CHECK( mode == ShadingMode::TOON );
                    CHECK_FALSE( DVDConverter::detail::IsLegacyShadingModel( model ) );
                    break;
                case aiShadingMode_PBR_BRDF:
                    CHECK( mode == ShadingMode::PBR_MR );
                    CHECK_FALSE( DVDConverter::detail::IsLegacyShadingModel( model ) );
                    break;
                default:
                    CHECK( mode == ShadingMode::PBR_MR );
                    CHECK( DVDConverter::detail::IsLegacyShadingModel( model ) );
                    break;
            }
        }

        ShadingMode unknown = ShadingMode::COUNT;
        CHECK_FALSE( DVDConverter::detail::AssimpShadingMode( aiShadingMode_PBR_BRDF + 1, unknown ) );
        CHECK_FALSE( DVDConverter::detail::IsLegacyShadingModel( aiShadingMode_PBR_BRDF + 1 ) );
    }

    TEST_CASE( "Legacy shininess reaches the conversion as the exponent for every format, rescaled only for ASE", "[mesh_import][materials]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ConsoleScope console{};

        const auto importedRoughness = []( const I32 shadingModel, const F32 shininess, const GeometryFormat format )
        {
            aiScene scene;
            scene.mNumMaterials = 1u;
            scene.mMaterials = new aiMaterial*[1u];
            scene.mMaterials[0] = new aiMaterial();
            const aiColor3D white{ 1.f, 1.f, 1.f };
            scene.mMaterials[0]->AddProperty( &shadingModel, 1, AI_MATKEY_SHADING_MODEL );
            scene.mMaterials[0]->AddProperty( &white, 1, AI_MATKEY_COLOR_SPECULAR );
            scene.mMaterials[0]->AddProperty( &shininess, 1, AI_MATKEY_SHININESS );

            Import::MaterialData material;
            DVDConverter::detail::TextureSearch search{};
            DVDConverter::detail::LoadSubMeshMaterial( material, &scene, search, 0u, Str<128>{ "synthetic" }, format, true );
            CHECK( material.shadingMode() == ShadingMode::PBR_MR );
            CHECK( material.metallic() == Catch::Approx( 0.f ) );
            return material.roughness();
        };

        const F32 expected = LegacyMaterial::BlinnPhongExponentToRoughness( 64.f );
        for ( U8 format = 0u; format < to_U8( GeometryFormat::COUNT ); ++format )
        {
            CAPTURE( format );
            const GeometryFormat geometryFormat = static_cast<GeometryFormat>( format );
            const F32 shininess = geometryFormat == GeometryFormat::ASE ? 64.f * LegacyMaterial::ASSIMP_ASE_SHININESS_SCALE : 64.f;
            CHECK( importedRoughness( aiShadingMode_Phong, shininess, geometryFormat ) == Catch::Approx( expected ) );
            CHECK( importedRoughness( aiShadingMode_Blinn, shininess, geometryFormat ) == Catch::Approx( expected ) );
        }

        // A Max-exported ASE glossiness of 0.5 is the Blinn exponent 2^5.
        CHECK( importedRoughness( aiShadingMode_Blinn, 0.5f * LegacyMaterial::ASSIMP_ASE_SHININESS_SCALE, GeometryFormat::ASE ) ==
               Catch::Approx( LegacyMaterial::BlinnPhongExponentToRoughness( 32.f ) ) );
    }

    TEST_CASE( "Import axis correction is applied once and preserves authored node transforms", "[mesh_import][render_smoke]" )
    {
        aiNode root;
        root.mNumChildren = 1u;
        root.mChildren = new aiNode*[1u]{ new aiNode{} };
        root.mChildren[0]->mParent = &root;
        auto& child = root.mChildren[0]->mTransformation;
        child.a1 = 2.f;
        child.b2 = 3.f;
        child.c3 = 4.f;
        child.a4 = 5.f;
        child.b4 = 7.f;
        child.c4 = 11.f;
        aiMatrix4x4 basis;
        aiMatrix4x4::RotationX( AI_MATH_HALF_PI_F, basis );
        MeshNodeData imported;
        CHECK( DVDConverter::PopulateNodeData( &root, imported, basis ) == 1u );
        mat4<F32> expected;
        AnimUtils::TransformMatrix( basis, expected );
        CHECK( imported._transform.compare( expected, 0.0001f ) );
        REQUIRE( imported._children.size() == 1u );
        AnimUtils::TransformMatrix( child, expected );
        CHECK( imported._children[0]._transform.compare( expected, 0.0001f ) );
    }

    TEST_CASE( "Import normalization changes mesh skeleton and animation in the same basis", "[mesh_import][render_smoke]" )
    {
        aiScene scene;
        scene.mRootNode = new aiNode{};
        scene.mRootNode->mTransformation.a4 = 2.f;
        scene.mNumMeshes = 1u;
        scene.mMeshes = new aiMesh*[1u]{ new aiMesh{} };
        aiMesh& mesh = *scene.mMeshes[0];
        mesh.mNumVertices = 1u;
        mesh.mVertices = new aiVector3D[1u]{ {1.f, 2.f, 3.f} };
        mesh.mNormals = new aiVector3D[1u]{ {0.f, 0.f, 1.f} };
        mesh.mNumBones = 1u;
        mesh.mBones = new aiBone*[1u]{ new aiBone{} };
        mesh.mBones[0]->mOffsetMatrix.b4 = -4.f;
        const aiVector3D skinnedBefore = scene.mRootNode->mTransformation *
                                        (mesh.mBones[0]->mOffsetMatrix * mesh.mVertices[0]);
        scene.mNumAnimations = 1u;
        scene.mAnimations = new aiAnimation*[1u]{ new aiAnimation{} };
        aiAnimation& animation = *scene.mAnimations[0];
        animation.mNumChannels = 1u;
        animation.mChannels = new aiNodeAnim*[1u]{ new aiNodeAnim{} };
        aiNodeAnim& channel = *animation.mChannels[0];
        channel.mNumPositionKeys = channel.mNumRotationKeys = channel.mNumScalingKeys = 1u;
        channel.mPositionKeys = new aiVectorKey[1u]{ {0., {2.f, 3.f, 4.f}} };
        channel.mRotationKeys = new aiQuatKey[1u]{ {0., aiQuaternion{aiVector3D{0.f, 0.f, 1.f}, 0.5f}} };
        channel.mScalingKeys = new aiVectorKey[1u]{ {0., {-2.f, 3.f, 4.f}} };
        const aiMatrix4x4 animatedBefore{ channel.mScalingKeys[0].mValue,
                                        channel.mRotationKeys[0].mValue, channel.mPositionKeys[0].mValue };
        aiMatrix4x4 rotation;
        aiMatrix4x4::RotationX( AI_MATH_HALF_PI_F, rotation );
        aiMatrix4x4 basis = rotation;
        basis.a1 *= 2.f; basis.a2 *= 2.f; basis.a3 *= 2.f;
        basis.b1 *= 2.f; basis.b2 *= 2.f; basis.b3 *= 2.f;
        basis.c1 *= 2.f; basis.c2 *= 2.f; basis.c3 *= 2.f;
        REQUIRE( DVDConverter::NormalizeScene( scene, {90.f, 0.f, 0.f}, 2.f ) );
        const auto checkVector = []( const aiVector3D& actual, const aiVector3D& expected )
        {
            CHECK( actual.x == Catch::Approx( expected.x ).margin( 0.0001f ) );
            CHECK( actual.y == Catch::Approx( expected.y ).margin( 0.0001f ) );
            CHECK( actual.z == Catch::Approx( expected.z ).margin( 0.0001f ) );
        };
        checkVector( mesh.mVertices[0], {2.f, -6.f, 4.f} );
        checkVector( mesh.mNormals[0], {0.f, -1.f, 0.f} );
        checkVector( mesh.mAABB.mMin, mesh.mVertices[0] );
        checkVector( mesh.mAABB.mMax, mesh.mVertices[0] );
        checkVector( scene.mRootNode->mTransformation *
                     (mesh.mBones[0]->mOffsetMatrix * mesh.mVertices[0]), basis * skinnedBefore );
        const aiMatrix4x4 animatedAfter{ channel.mScalingKeys[0].mValue,
                                       channel.mRotationKeys[0].mValue, channel.mPositionKeys[0].mValue };
        checkVector( animatedAfter * (basis * aiVector3D{1.f, 2.f, 3.f}),
                     basis * (animatedBefore * aiVector3D{1.f, 2.f, 3.f}) );
    }

    TEST_CASE( "Import normalization rejects invalid settings before changing the scene", "[mesh_import][render_smoke]" )
    {
        aiScene scene;
        scene.mRootNode = new aiNode{};
        const aiMatrix4x4 original = scene.mRootNode->mTransformation;
        CHECK_FALSE( DVDConverter::NormalizeScene( scene, {45.f, 0.f, 0.f}, 1.f ) );
        CHECK_FALSE( DVDConverter::NormalizeScene( scene, {0.f, 0.f, 0.f}, 0.f ) );
        CHECK_FALSE( DVDConverter::NormalizeScene( scene, {0.f, 0.f, 0.f}, -1.f ) );
        CHECK_FALSE( DVDConverter::NormalizeScene( scene, {0.f, 0.f, 0.f}, std::numeric_limits<F32>::infinity() ) );
        CHECK( scene.mRootNode->mTransformation == original );
    }

    TEST_CASE( "Model source hashes follow every recorded file", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() / ("divide-model-hash-" + std::to_string( suffix ));
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        const auto write = [&]( const char* name, const std::string_view text )
        {
            REQUIRE( writeFile( ResourcePath{ directory }, name, text.data(), text.size(), FileType::BINARY ) == FileError::NONE );
        };

        Import::ImportData data( ResourcePath{ directory.string() }, "model.obj" );
        data._sourceFiles = { "model.obj" };

        write( "model.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n" );
        U64 original = 0u;
        REQUIRE( data.hashSourceFiles( original ) );
        CHECK( original != 0u );
        U64 repeated = 0u;
        REQUIRE( data.hashSourceFiles( repeated ) );
        CHECK( repeated == original );

        write( "model.obj", "v 0 0 0\nv 2 0 0\nv 0 1 0\nf 1 2 3\n" );
        U64 editedGeometry = 0u;
        REQUIRE( data.hashSourceFiles( editedGeometry ) );
        CHECK( editedGeometry != original );

        write( "model.mtl", "newmtl red\nKd 1 0 0\n" );
        data._sourceFiles = { "model.obj", "model.mtl" };
        U64 withMaterials = 0u;
        REQUIRE( data.hashSourceFiles( withMaterials ) );
        CHECK( withMaterials != editedGeometry );
        write( "model.mtl", "newmtl red\nKd 0 1 0\n" );
        U64 editedMaterials = 0u;
        REQUIRE( data.hashSourceFiles( editedMaterials ) );
        CHECK( editedMaterials != withMaterials );

        data._sourceFiles = { "model.obj", "missing.bin" };
        U64 unreadable = 1u;
        CHECK_FALSE( data.hashSourceFiles( unreadable ) );
        CHECK( unreadable == 0u );
        data._sourceFiles.clear();
        CHECK_FALSE( data.hashSourceFiles( unreadable ) );
    }

    TEST_CASE( "Assimp displacement selects relief without reinterpreting OBJ bump maps", "[mesh_import][materials][parallax]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath root = getTemporaryDirectory() / ResourcePath{ "divide-relief-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( root ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removed = removeDirectory( root );
            DIVIDE_UNUSED( removed );
        };
        REQUIRE( writeFile( root, "relief.png", "data", 4u, FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( root, "bump.png", "data", 4u, FileType::BINARY ) == FileError::NONE );

        aiScene scene{};
        auto* mat = new aiMaterial{};
        scene.mMaterials = new aiMaterial*[1]{ mat };
        scene.mNumMaterials = 1u;
        const F32 strength = 0.875f;
        REQUIRE( mat->AddProperty( &strength, 1u, AI_MATKEY_BUMPSCALING ) == AI_SUCCESS );
        const auto addMap = [mat]( aiTextureType type, const char* name )
        {
            const aiString file{ name };
            REQUIRE( mat->AddProperty( &file, AI_MATKEY_TEXTURE( type, 0 ) ) == AI_SUCCESS );
        };
        BumpMethod expected = BumpMethod::PARALLAX_OCCLUSION;
        const char* height = "relief.png";
        const char* normal = "";
        SECTION( "Displacement alone" )
        {
            addMap( aiTextureType_DISPLACEMENT, height );
        }
        SECTION( "OBJ map_bump alone" )
        {
            addMap( aiTextureType_HEIGHT, "bump.png" );
            expected = BumpMethod::NORMAL;
            normal = "bump.png";
            height = "";
        }
        SECTION( "An unresolved normal leaves the OBJ bump fallback intact" )
        {
            addMap( aiTextureType_NORMALS, "missing-divide-normal.png" );
            normal = "bump.png";
            addMap( aiTextureType_HEIGHT, normal );
            expected = BumpMethod::NORMAL;
            height = "";
        }
        SECTION( "A separate normal disambiguates height" )
        {
            normal = "bump.png";
            addMap( aiTextureType_NORMALS, normal );
            addMap( aiTextureType_HEIGHT, height );
        }
        SECTION( "Explicit displacement takes precedence" )
        {
            normal = "bump.png";
            addMap( aiTextureType_NORMAL_CAMERA, normal );
            addMap( aiTextureType_HEIGHT, normal );
            addMap( aiTextureType_DISPLACEMENT, height );
        }
        SECTION( "Missing displacement leaves relief disabled" )
        {
            addMap( aiTextureType_DISPLACEMENT, "missing-divide-relief.png" );
            height = "";
            expected = BumpMethod::NONE;
        }

        Import::MaterialData imported{};
        DVDConverter::detail::TextureSearch search{ ._modelDirectory = root };
        DVDConverter::detail::LoadSubMeshMaterial( imported,              //material
                                                   &scene,                //source
                                                   search,                //textureSearch
                                                   0u,                    //materialIndex
                                                   "relief",              //materialName
                                                   GeometryFormat::OBJ,   //format
                                                   true );                //convertHeightToBumpMap
        ByteBuffer bytes;
        REQUIRE( imported.serialize( bytes ) );
        Import::MaterialData restored{};
        REQUIRE( restored.deserialize( bytes ) );
        CHECK( restored.bumpMethod() == expected );
        CHECK( restored.parallaxFactor() == 0.05f );
        const auto& map = restored._textures[to_base( TextureSlot::HEIGHTMAP )];
        CHECK( std::string_view{ map.textureName().c_str() } == height );
        CHECK_FALSE( map.srgb() );
        CHECK( std::string_view{ restored._textures[to_base( TextureSlot::NORMALMAP )].textureName().c_str() } == normal );
    }

    TEST_CASE( "Texture fallback probes record missed higher-priority paths", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath texturesRoot = getTemporaryDirectory() / ResourcePath{ "divide-tex-fallback-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( texturesRoot ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( texturesRoot );
            DIVIDE_UNUSED( removeError );
        };

        const ResourcePath previousTextures = Paths::g_texturesLocation;
        Paths::g_texturesLocation = texturesRoot;
        SCOPE_EXIT
        {
            Paths::g_texturesLocation = previousTextures;
        };

        REQUIRE( writeFile( texturesRoot, "albedo.png", "png-bytes", 9u, FileType::BINARY ) == FileError::NONE );

        auto* material = new aiMaterial{};
        aiString diffuseName{ "albedo.jpg" };
        REQUIRE( material->AddProperty( &diffuseName, AI_MATKEY_TEXTURE( aiTextureType_DIFFUSE, 0 ) ) == AI_SUCCESS );
        aiColor4D diffuse{ 1.f, 1.f, 1.f, 1.f };
        REQUIRE( material->AddProperty( &diffuse, 1, AI_MATKEY_COLOR_DIFFUSE ) == AI_SUCCESS );
        const aiTextureOp diffuseOp = aiTextureOp_Multiply;
        REQUIRE( material->AddProperty( &diffuseOp, 1, AI_MATKEY_TEXOP_DIFFUSE( 0 ) ) == AI_SUCCESS );

        aiScene scene{};
        scene.mMaterials = new aiMaterial*[1]{ material };
        scene.mNumMaterials = 1u;

        Import::ImportData deps( texturesRoot, "model.obj" );
        deps._sourceFiles = { "model.obj" };
        deps._sourceHash = 0xA5A5A5A5A5A5A5A5ull;

        Import::MaterialData imported{};
        DVDConverter::detail::TextureSearch search{ ._textureFolderName = ResourcePath{ "modelDir" } };
        DVDConverter::detail::LoadSubMeshMaterial( imported,
                                                   &scene,
                                                   search,
                                                   0u,
                                                   "fallback_mat",
                                                   GeometryFormat::OBJ,
                                                   false,
                                                   &deps );

        const auto hasTexSuffix = [&]( const std::string_view texSuffix )
        {
            for ( const string& entry : deps._sourceFiles )
            {
                if ( entry.starts_with( "tex:" ) && entry.ends_with( texSuffix ) )
                {
                    return true;
                }
            }
            return false;
        };
        INFO( "sourceFiles=" << deps._sourceFiles.size() );
        for ( const string& entry : deps._sourceFiles )
        {
            UNSCOPED_INFO( entry.c_str() );
        }
        CHECK( hasTexSuffix( "albedo.jpg" ) );
        CHECK( hasTexSuffix( "albedo.png" ) );
        CHECK( deps._sourceHash != 0u );
        CHECK( deps._sourceHash != 0xA5A5A5A5A5A5A5A5ull );
    }

    TEST_CASE( "Backup texture extensions keep the authored folder", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath texturesRoot = getTemporaryDirectory() / ResourcePath{ "divide-tex-backup-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( texturesRoot / "nested" ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( texturesRoot );
            DIVIDE_UNUSED( removeError );
        };

        const ResourcePath previousTextures = Paths::g_texturesLocation;
        Paths::g_texturesLocation = texturesRoot;
        SCOPE_EXIT
        {
            Paths::g_texturesLocation = previousTextures;
        };

        // An unrelated same-named image at the root must not win over the authored folder
        REQUIRE( writeFile( texturesRoot, "albedo.png", "root", 4u, FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( texturesRoot / "nested", "albedo.png", "nested", 6u, FileType::BINARY ) == FileError::NONE );

        DVDConverter::detail::TextureSearch search{ ._textureFolderName = ResourcePath{ "modelDir" } };
        ResourcePath foundPath;
        string foundName;
        vector<ResourcePath> misses;
        REQUIRE( DVDConverter::detail::FindTextureFile( nullptr, search, "nested/albedo.jpg", foundPath, foundName, &misses ) );
        CHECK( foundPath == texturesRoot );
        CHECK( foundName == "nested/albedo.png" );
        REQUIRE( misses.size() == 1u );
        CHECK( misses.front() == texturesRoot / "nested/albedo.jpg" );
    }

    TEST_CASE( "A texture seen missing and then present in one import leaves it uncacheable", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath texturesRoot = getTemporaryDirectory() / ResourcePath{ "divide-tex-conflict-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( texturesRoot ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( texturesRoot );
            DIVIDE_UNUSED( removeError );
        };

        const ResourcePath previousTextures = Paths::g_texturesLocation;
        Paths::g_texturesLocation = texturesRoot;
        SCOPE_EXIT
        {
            Paths::g_texturesLocation = previousTextures;
        };

        auto* material = new aiMaterial{};
        aiString diffuseName{ "albedo.png" };
        REQUIRE( material->AddProperty( &diffuseName, AI_MATKEY_TEXTURE( aiTextureType_DIFFUSE, 0 ) ) == AI_SUCCESS );
        aiColor4D diffuse{ 1.f, 1.f, 1.f, 1.f };
        REQUIRE( material->AddProperty( &diffuse, 1, AI_MATKEY_COLOR_DIFFUSE ) == AI_SUCCESS );

        aiScene scene{};
        scene.mMaterials = new aiMaterial*[1]{ material };
        scene.mNumMaterials = 1u;

        Import::ImportData deps( texturesRoot, "model.obj" );
        deps._sourceFiles = { "model.obj" };
        deps._sourceFileHashes = { 0xA5A5A5A5A5A5A5A5ull };
        deps._sourceHash = 0xA5A5A5A5A5A5A5A5ull;

        const auto loadMaterial = [&]()
        {
            Import::MaterialData imported{};
            DVDConverter::detail::TextureSearch search{ ._textureFolderName = ResourcePath{ "modelDir" } };
            DVDConverter::detail::LoadSubMeshMaterial( imported, &scene, search, 0u, "conflict_mat", GeometryFormat::OBJ, false, &deps );
        };

        loadMaterial();
        const U64 missingHash = deps._sourceHash;
        CHECK( missingHash != 0u );

        loadMaterial();
        CHECK( deps._sourceHash == missingHash );

        REQUIRE( writeFile( texturesRoot, "albedo.png", "png-bytes", 9u, FileType::BINARY ) == FileError::NONE );
        loadMaterial();
        CHECK( deps._sourceHash == 0u );
    }

    TEST_CASE( "An absent OBJ material library is a cache dependency", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath modelDir = getTemporaryDirectory() / ResourcePath{ "divide-absent-mtl-" + std::to_string( suffix ) };
        const ResourcePath cacheDir = getTemporaryDirectory() / ResourcePath{ "divide-absent-mtl-cache-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( modelDir ) == FileError::NONE );
        REQUIRE( createDirectory( cacheDir ) == FileError::NONE );
        SCOPE_EXIT
        {
            DIVIDE_UNUSED( removeDirectory( modelDir ) );
            DIVIDE_UNUSED( removeDirectory( cacheDir ) );
        };

        constexpr const char* kObj =
            "mtllib authored.mtl\n"
            "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
            "vt 0 0\nvn 0 0 1\n"
            "usemtl mat\n"
            "f 1/1/1 2/1/1 3/1/1\n";
        constexpr const char* kMtl =
            "newmtl mat\n"
            "Kd 1 0 0\n";
        REQUIRE( writeFile( modelDir, "model.obj", kObj, std::strlen( kObj ), FileType::BINARY ) == FileError::NONE );

        const ResourcePath previousGeometryCache = Paths::g_geometryCacheLocation;
        Paths::g_geometryCacheLocation = cacheDir;
        SCOPE_EXIT
        {
            Paths::g_geometryCacheLocation = previousGeometryCache;
        };

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            context.terminate();
        };
        REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );

        Import::ImportData imported( modelDir, "model.obj" );
        REQUIRE( MeshImporter::TestHooks::LoadMeshDataFromFile( context, imported ) );
        REQUIRE( imported._sourceHash != 0u );

        bool sawAuthoredLibrary = false;
        for ( const string& entry : imported._sourceFiles )
        {
            UNSCOPED_INFO( entry.c_str() );
            sawAuthoredLibrary = sawAuthoredLibrary || (entry.starts_with( "tex:" ) && entry.ends_with( "authored.mtl" ));
        }
        CHECK( sawAuthoredLibrary );

        U64 absentHash = 0u;
        REQUIRE( imported.hashSourceFiles( absentHash ) );
        CHECK( absentHash == imported._sourceHash );

        REQUIRE( writeFile( modelDir, "authored.mtl", kMtl, std::strlen( kMtl ), FileType::BINARY ) == FileError::NONE );
        U64 presentHash = 0u;
        REQUIRE( imported.hashSourceFiles( presentHash ) );
        CHECK( presentHash != absentHash );
    }

    TEST_CASE( "A zero Assimp source hash survives texture dependency mixing", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath texturesRoot = getTemporaryDirectory() / ResourcePath{ "divide-tex-hash0-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( texturesRoot ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( texturesRoot );
            DIVIDE_UNUSED( removeError );
        };

        const ResourcePath previousTextures = Paths::g_texturesLocation;
        Paths::g_texturesLocation = texturesRoot;
        SCOPE_EXIT
        {
            Paths::g_texturesLocation = previousTextures;
        };

        REQUIRE( writeFile( texturesRoot, "albedo.png", "png-bytes", 9u, FileType::BINARY ) == FileError::NONE );

        auto* material = new aiMaterial{};
        aiString diffuseName{ "albedo.png" };
        REQUIRE( material->AddProperty( &diffuseName, AI_MATKEY_TEXTURE( aiTextureType_DIFFUSE, 0 ) ) == AI_SUCCESS );
        aiColor4D diffuse{ 1.f, 1.f, 1.f, 1.f };
        REQUIRE( material->AddProperty( &diffuse, 1, AI_MATKEY_COLOR_DIFFUSE ) == AI_SUCCESS );
        const aiTextureOp diffuseOp = aiTextureOp_Multiply;
        REQUIRE( material->AddProperty( &diffuseOp, 1, AI_MATKEY_TEXOP_DIFFUSE( 0 ) ) == AI_SUCCESS );

        aiScene scene{};
        scene.mMaterials = new aiMaterial*[1]{ material };
        scene.mNumMaterials = 1u;

        Import::ImportData deps( texturesRoot, "model.obj" );
        deps._sourceFiles = { "model.obj" };
        deps._sourceHash = 0u; // Assimp open-mismatch / unreadable snapshot

        Import::MaterialData imported{};
        DVDConverter::detail::TextureSearch search{ ._textureFolderName = ResourcePath{ "modelDir" } };
        DVDConverter::detail::LoadSubMeshMaterial( imported,
                                                   &scene,
                                                   search,
                                                   0u,
                                                   "hash0_mat",
                                                   GeometryFormat::OBJ,
                                                   false,
                                                   &deps );

        const auto hasTexSuffix = [&]( const std::string_view texSuffix )
        {
            for ( const string& entry : deps._sourceFiles )
            {
                if ( entry.starts_with( "tex:" ) && entry.ends_with( texSuffix ) )
                {
                    return true;
                }
            }
            return false;
        };
        INFO( "sourceFiles=" << deps._sourceFiles.size() );
        for ( const string& entry : deps._sourceFiles )
        {
            UNSCOPED_INFO( entry.c_str() );
        }
        CHECK( hasTexSuffix( "albedo.png" ) );
        CHECK( deps._sourceHash == 0u );
    }

    TEST_CASE( "Assimp open mismatch on a textured model skips geometry cache persistence", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath modelDir = getTemporaryDirectory() / ResourcePath{ "divide-assimp-reopen-" + std::to_string( suffix ) };
        const ResourcePath cacheDir = getTemporaryDirectory() / ResourcePath{ "divide-assimp-reopen-cache-" + std::to_string( suffix ) };
        const ResourcePath texturesRoot = getTemporaryDirectory() / ResourcePath{ "divide-assimp-reopen-tex-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( modelDir ) == FileError::NONE );
        REQUIRE( createDirectory( cacheDir ) == FileError::NONE );
        REQUIRE( createDirectory( texturesRoot ) == FileError::NONE );
        SCOPE_EXIT
        {
            DIVIDE_UNUSED( removeDirectory( modelDir ) );
            DIVIDE_UNUSED( removeDirectory( cacheDir ) );
            DIVIDE_UNUSED( removeDirectory( texturesRoot ) );
        };

        constexpr const char* kObjA =
            "mtllib model.mtl\n"
            "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
            "vt 0 0\nvn 0 0 1\n"
            "usemtl mat\n"
            "f 1/1/1 2/1/1 3/1/1\n";
        constexpr const char* kObjB =
            "mtllib model.mtl\n"
            "v 0 0 0\nv 2 0 0\nv 0 1 0\n"
            "vt 0 0\nvn 0 0 1\n"
            "usemtl mat\n"
            "f 1/1/1 2/1/1 3/1/1\n";
        constexpr const char* kMtl =
            "newmtl mat\n"
            "Kd 1 1 1\n"
            "map_Kd albedo.png\n";
        REQUIRE( writeFile( modelDir, "model.obj", kObjA, std::strlen( kObjA ), FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( modelDir, "model.mtl", kMtl, std::strlen( kMtl ), FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( texturesRoot, "albedo.png", "png-bytes", 9u, FileType::BINARY ) == FileError::NONE );

        const ResourcePath previousTextures = Paths::g_texturesLocation;
        const ResourcePath previousGeometryCache = Paths::g_geometryCacheLocation;
        Paths::g_texturesLocation = texturesRoot;
        Paths::g_geometryCacheLocation = cacheDir;
        SCOPE_EXIT
        {
            Paths::g_texturesLocation = previousTextures;
            Paths::g_geometryCacheLocation = previousGeometryCache;
            DVDConverter::TestHooks::ClearPostImportReopenRewrite();
        };

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            context.terminate();
        };
        REQUIRE( context.config().debug.cache.enabled );
        REQUIRE( context.config().debug.cache.geometry );
        REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );

        Import::ImportData cacheIdentity( modelDir, "model.obj" );
        const string cacheStem = Import::FlatGeometryCacheFileName( cacheIdentity );
        const string cacheGeomName = Util::StringFormat( "{}.DVDGeom", cacheStem );
        const ResourcePath cacheFile = cacheDir / cacheGeomName.c_str();

        // Control: stable Assimp opens must persist geometry through MeshImporter::loadMeshDataFromFile
        {
            REQUIRE( writeFile( modelDir, "model.obj", kObjA, std::strlen( kObjA ), FileType::BINARY ) == FileError::NONE );
            Import::ImportData control( modelDir, "model.obj" );
            REQUIRE( MeshImporter::TestHooks::LoadMeshDataFromFile( context, control ) );
            CHECK( control._sourceHash != 0u );
            REQUIRE_FALSE( control._sourceFiles.empty() );
            REQUIRE( fileExists( cacheFile ) );
            DIVIDE_UNUSED( deleteFile( cacheDir, cacheGeomName ) );
            REQUIRE_FALSE( fileExists( cacheFile ) );
        }

        // Mismatch: rewrite model bytes after ReadFile so RecordingIOSystem combinedHash is 0;
        // MeshImporter must skip writing the geometry cache even though texture deps are mixed in.
        REQUIRE( writeFile( modelDir, "model.obj", kObjA, std::strlen( kObjA ), FileType::BINARY ) == FileError::NONE );
        DVDConverter::TestHooks::SetPostImportReopenRewrite(
            "model.obj",
            [&]()
            {
                (void)writeFile( modelDir, "model.obj", kObjB, std::strlen( kObjB ), FileType::BINARY );
            } );

        Import::ImportData mismatch( modelDir, "model.obj" );
        REQUIRE( MeshImporter::TestHooks::LoadMeshDataFromFile( context, mismatch ) );
        DVDConverter::TestHooks::ClearPostImportReopenRewrite();

        bool sawTextureDep = false;
        for ( const string& entry : mismatch._sourceFiles )
        {
            if ( entry.starts_with( "tex:" ) && entry.ends_with( "albedo.png" ) )
            {
                sawTextureDep = true;
                break;
            }
        }
        CHECK( sawTextureDep );
        CHECK( mismatch._sourceHash == 0u );
        CHECK_FALSE( fileExists( cacheFile ) );
    }

    TEST_CASE( "A geometry cache is rejected when its sources changed or its animation cache is missing", "[mesh_import][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() / ("divide-geometry-cache-" + std::to_string( suffix ));
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        const auto write = [&]( const char* name, const std::string_view text )
        {
            REQUIRE( writeFile( ResourcePath{ directory }, name, text.data(), text.size(), FileType::BINARY ) == FileError::NONE );
        };

        Application app;
        PlatformContext context{ app };
        const ResourcePath path{ directory.string() };
        write( "model.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n" );
        write( "model.mtl", "newmtl red\nKd 1 0 0\n" );

        const vector<string> sourceFiles{ "model.obj", "model.mtl" };
        U64 cachedHash = 0u;
        {
            Import::ImportData hashing( path, "model.obj" );
            hashing._sourceFiles = sourceFiles;
            REQUIRE( hashing.hashSourceFiles( cachedHash ) );
        }

        const auto writeCache = [&]( const size_t animationCount, const bool useDualQuat = true, const bool withGeometryPlaceholder = false )
        {
            ByteBuffer buffer;
            buffer << Import::GEOMETRY_CACHE_VERSION;
            buffer << _ID( "BufferEntryPoint" );
            buffer << Str<256>{ "model.obj" };
            buffer << path;
            buffer << useDualQuat;
            buffer << animationCount;
            buffer << to_U32( sourceFiles.size() );
            for ( const string& file : sourceFiles )
            {
                buffer << file;
            }
            buffer << cachedHash;
            // One payload byte past the header so the empty-geometry guard is not what rejects the fixture
            if ( withGeometryPlaceholder )
            {
                buffer << U8{ 0xABu };
            }
            REQUIRE( buffer.dumpToFile( path, "model.obj.DVDGeom" ) );
        };

        const auto writeMinAnimationRecord = [&]()
        {
            ByteBuffer animations;
            animations << _ID( "DVDAnimId" );
            animations << Import::GeometryCacheByteBufferVersion();
            animations << Str<256>{ "model.obj" };
            animations << path;
            animations << cachedHash;
            AnimEvaluator::save( AnimEvaluator{}, animations );
            REQUIRE( animations.dumpToFile( path, "model.obj.DVDAnim" ) );
        };

        SECTION( "A cache with matching sources but no geometry is a cache miss" )
        {
            writeCache( 0u );
            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
        }

        SECTION( "A changed companion file is a cache miss" )
        {
            writeCache( 0u );
            write( "model.mtl", "newmtl red\nKd 0 0 1\n" );
            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
        }

        SECTION( "A recorded file that cannot be read is a cache miss" )
        {
            writeCache( 0u );
            const FileError removeError = deleteFile( ResourcePath{ directory / "model.mtl" } );
            DIVIDE_UNUSED( removeError );
            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
        }

        SECTION( "Animated geometry without a matching animation cache is a cache miss" )
        {
            writeCache( 2u );
            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
            CHECK( data._animationCount == 0u );

            ByteBuffer animations;
            animations << _ID( "DVDAnimId" );
            animations << Import::GeometryCacheByteBufferVersion();
            animations << Str<256>{ "model.obj" };
            animations << path;
            animations << (cachedHash + 1u);
            REQUIRE( animations.dumpToFile( path, "model.obj.DVDAnim" ) );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
            CHECK( data._animationCount == 0u );
        }

        SECTION( "A short animation cache with only a format trailer is a miss without mutating animationCount" )
        {
            writeCache( 1u );
            const char animationTrailer = static_cast<char>( ByteBuffer::BUFFER_FORMAT_VERSION );
            REQUIRE( writeFile( path, "model.obj.DVDAnim", &animationTrailer, 1u, FileType::BINARY ) == FileError::NONE );

            Import::ImportData data( path, "model.obj" );
            data._animationCount = 0u;
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
            CHECK( data._animationCount == 0u );
        }

        SECTION( "A one-clip cache miss leaves animationCount at zero so reimport can count from scratch" )
        {
            writeCache( 1u );
            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
            CHECK( data._animationCount == 0u );

            // DVDConverter increments once per non-zero-length clip; a stale count of 1 would become 2
            ++data._animationCount;
            CHECK( data._animationCount == 1u );
        }

        SECTION( "An impossible source-file count is a cache miss" )
        {
            ByteBuffer buffer;
            buffer << Import::GEOMETRY_CACHE_VERSION;
            buffer << _ID( "BufferEntryPoint" );
            buffer << Str<256>{ "model.obj" };
            buffer << path;
            buffer << true;
            buffer << size_t{ 0u };
            buffer << to_U32( 0xFFFFFFFFu );
            buffer << cachedHash;
            REQUIRE( buffer.dumpToFile( path, "model.obj.DVDGeom" ) );

            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
            CHECK( data._animationCount == 0u );
        }

        SECTION( "A truncated source-file list is a cache miss" )
        {
            ByteBuffer buffer;
            buffer << Import::GEOMETRY_CACHE_VERSION;
            buffer << _ID( "BufferEntryPoint" );
            buffer << Str<256>{ "model.obj" };
            buffer << path;
            buffer << true;
            buffer << size_t{ 0u };
            buffer << to_U32( 2u );
            buffer << string{ "model.obj" };
            // Second path and the rest of the header are missing
            REQUIRE( buffer.dumpToFile( path, "model.obj.DVDGeom" ) );

            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
        }

        SECTION( "An animation header with no payload is a cache miss" )
        {
            writeCache( 1u );
            ByteBuffer animations;
            animations << _ID( "DVDAnimId" );
            animations << Import::GeometryCacheByteBufferVersion();
            animations << Str<256>{ "model.obj" };
            animations << path;
            animations << cachedHash;
            REQUIRE( animations.dumpToFile( path, "model.obj.DVDAnim" ) );

            Import::ImportData data( path, "model.obj" );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
            CHECK( data._animationCount == 0u );
        }

        SECTION( "AnimationCountFitsRemainingPayload accepts a fitting count and rejects a small impossible one" )
        {
            const size_t minBytes = Import::detail::MinimumAnimationRecordBytes();
            REQUIRE( minBytes > 0u );
            CHECK( Import::detail::AnimationCountFitsRemainingPayload( 0u, 0u ) );
            CHECK( Import::detail::AnimationCountFitsRemainingPayload( 1u, minBytes ) );
            CHECK( Import::detail::AnimationCountFitsRemainingPayload( 2u, minBytes * 2u ) );
            CHECK_FALSE( Import::detail::AnimationCountFitsRemainingPayload( 2u, minBytes ) );
        }

        SECTION( "An impossible animationCount with nonempty geometry is a miss before publish" )
        {
            // Count 2 cannot fit one min record; useDualQuat=false is a publish canary
            writeCache( 2u, false, true );
            writeMinAnimationRecord();

            Import::ImportData data( path, "model.obj" );
            REQUIRE( data._useDualQuatAnimation );
            CHECK_FALSE( data.loadFromFile( context, path, "model.obj" ) );
            CHECK( data._animationCount == 0u );
            CHECK( data._animations.empty() );
            // Count validation rejected before publish: dual-quat flag and VB stay untouched
            CHECK( data._useDualQuatAnimation );
            CHECK( data._vertexBuffer == nullptr );
        }
    }

    TEST_CASE( "Shared scene node handles keep independent resource references", "[mesh_import][vegetation][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        ResourceDescriptor<TransformNode> descriptor{ "shared-scene-node-test" };
        descriptor.waitForReady( true );
        Handle<TransformNode> owner = CreateResource( descriptor );
        REQUIRE( owner != INVALID_HANDLE<TransformNode> );
        const Handle<TransformNode> original = owner;
        REQUIRE( Get( original ) != nullptr );
        SceneNodeHandle first = FromSharedHandle( owner );
        SceneNodeHandle second = FromSharedHandle( owner );
        bool firstOwned = true;
        bool secondOwned = true;
        SCOPE_EXIT
        {
            if ( firstOwned )
            {
                first._deleter();
            }
            if ( secondOwned )
            {
                second._deleter();
            }
            DestroyResource( owner );
        };

        first._deleter();
        firstOwned = false;
        ResourceCache::OnFrameStart();
        CHECK( Get( original ) != nullptr );

        DestroyResource( owner );
        ResourceCache::OnFrameStart();
        CHECK( Get( original ) == second._nodePtr );

        second._deleter();
        secondOwned = false;
        ResourceCache::OnFrameStart();
        CHECK( Get( original ) == nullptr );
    }

    TEST_CASE( "Submesh resources stay with the owning geometry buffer", "[mesh_import][editor]" )
    {
        Import::SubMeshData data{};
        data.name( "shared-name" );
        data._index = 7u;
        const auto original = Import::SubMeshDescriptor( data, 1u, 3u );
        CHECK( original.data().x == 3u );
        CHECK( original.data().y == 7u );
        CHECK( original.getHash() == Import::SubMeshDescriptor( data, 1u, 3u ).getHash() );
        CHECK( original.getHash() != Import::SubMeshDescriptor( data, 2u, 3u ).getHash() );
        CHECK( original.getHash() != Import::SubMeshDescriptor( data, 0x100000001ull, 3u ).getHash() );
    }

    TEST_CASE( "The node of an animated model only keeps the axis correction of the import", "[mesh_import]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        aiNode root;
        aiMatrix4x4 rotation, translation, basis;
        aiMatrix4x4::RotationX( -AI_MATH_HALF_PI_F, rotation );
        aiMatrix4x4::Translation( { 1.f, 2.f, 3.f }, translation );
        aiMatrix4x4::Scaling( { 0.01f, 0.01f, 0.01f }, basis );
        root.mTransformation = translation * rotation;

        MeshNodeData imported;
        CHECK( DVDConverter::PopulateNodeData( &root, imported, basis ) == 0u );
        CHECK( ModelNodeTransform( imported, nullptr ).compare( imported._transform, EPSILON_F32 ) );

        Animation::GreyboxCharacterDescriptor descriptor{};
        descriptor._jointCount = Animation::GreyboxCharacterDescriptor::MIN_JOINTS;
        Animation::GreyboxCharacter character = Animation::BuildGreyboxCharacter( descriptor );
        REQUIRE( character._root != nullptr );
        AnimUtils::TransformMatrix( root.mTransformation, character._root->_localTransform );

        SceneAnimator animator{ false };
        REQUIRE( animator.init( context, MOV( character._root ) ) );

        mat4<F32> expected;
        AnimUtils::TransformMatrix( basis, expected );
        CHECK( ModelNodeTransform( imported, &animator ).compare( expected, 0.0001f ) );
    }

    TEST_CASE( "Rigid parts of an animated model keep the root transform that its skinned meshes get from their pose", "[mesh_import]" )
    {
        const auto toMatrix = []( const aiVector3D& scale, const F32 angle, const aiVector3D& translation )
        {
            mat4<F32> ret;
            AnimUtils::TransformMatrix( aiMatrix4x4( scale, aiQuaternion( aiVector3D( 1.f, 0.f, 0.f ), angle ), translation ), ret );
            return ret;
        };

        // root -> armature -> skinned character and rigid belt, armature -> hand -> rigid weapon
        const mat4<F32> root     = toMatrix( { 2.f, 2.f, 2.f }, -AI_MATH_HALF_PI_F, { 1.f, 2.f, 3.f } );
        const mat4<F32> armature = toMatrix( { 0.5f, 0.5f, 0.5f }, 0.7f, { -4.f, 0.f, 1.f } );
        const mat4<F32> hand     = toMatrix( { 1.f, 1.f, 1.f }, 0.3f, { 0.f, 5.f, 0.f } );
        const mat4<F32> weapon   = toMatrix( { 1.f, 1.f, 3.f }, 1.1f, { 0.f, 0.f, 6.f } );

        mat4<F32> rigid = root;
        const mat4<F32> armatureNode = ModelChildTransform( armature, true, rigid );
        CHECK( armatureNode.compare( armature, EPSILON_F32 ) );
        CHECK( (rigid * armatureNode).compare( armature * root, 0.0001f ) );

        const mat4<F32> handNode = ModelChildTransform( hand, false, rigid );
        CHECK( rigid.compare( MAT4_IDENTITY, EPSILON_F32 ) );
        const mat4<F32> weaponNode = ModelChildTransform( weapon, false, rigid );
        CHECK( weaponNode.compare( weapon, EPSILON_F32 ) );
        CHECK( (weaponNode * handNode * armatureNode).compare( weapon * hand * armature * root, 0.0001f ) );

        // A node scaled to zero has no inverse
        const mat4<F32> hidden = toMatrix( { 0.f, 0.f, 0.f }, 0.3f, { 1.f, 0.f, 0.f } );
        rigid = root;
        CHECK( ModelChildTransform( hidden, true, rigid ).compare( hidden, EPSILON_F32 ) );
        CHECK( rigid.compare( MAT4_IDENTITY, EPSILON_F32 ) );
    }

    TEST_CASE( "Model transform nodes carry their own names", "[mesh_import]" )
    {
        MeshNodeData root{};
        root._name = "RootNode";
        root._children.resize( 2u );
        root._children[1]._name = "Hand";

        MeshNodeData& hips = root._children[0];
        hips._name = "Hips";
        hips._children.resize( 2u );
        hips._children[0]._name = "Spine";

        CHECK( TransformNodeName( root, 0u ) == "Hips" );
        CHECK( TransformNodeName( root, 1u ) == "Hand" );
        CHECK( TransformNodeName( hips, 0u ) == "Spine" );
        CHECK( TransformNodeName( hips, 1u ) == "Hips_1" );
    }

    TEST_CASE( "Mesh roots leave geometry draws to their submeshes", "[mesh_import][render_smoke]" )
    {
        Mesh mesh{ ResourceDescriptor<Mesh>{ "mesh-root-test" } };
        GenericDrawCommandContainer commands;
        mesh.buildDrawCommands( nullptr, commands );
        CHECK( commands.empty() );

        commands.emplace_back();
        mesh.buildDrawCommands( nullptr, commands );
        CHECK( commands.size() == 1u );
    }

    TEST_CASE( "Shared skeleton bone bindings retain stable indices and reject conflicts", "[mesh_import][render_smoke]" )
    {
        using namespace DVDConverter::detail;

        Bone bone{ "shared", nullptr };
        U16 nextBoneIndex = 0u;
        mat4<F32> offset = MAT4_IDENTITY;
        offset._41 = 23.f;

        CHECK( RegisterBoneBinding( bone, offset, nextBoneIndex ) == BoneBindingStatus::REGISTERED );
        CHECK( bone._boneID == 0u );
        CHECK( nextBoneIndex == 1u );
        CHECK( bone._offsetMatrix.compare( offset, EPSILON_F32 ) );

        CHECK( RegisterBoneBinding( bone, offset, nextBoneIndex ) == BoneBindingStatus::REUSED );
        mat4<F32> roundedOffset = offset;
        roundedOffset._41 += 0.00005f;
        CHECK( RegisterBoneBinding( bone, roundedOffset, nextBoneIndex ) == BoneBindingStatus::REUSED );
        CHECK( nextBoneIndex == 1u );

        mat4<F32> conflictingOffset = offset;
        conflictingOffset._41 += 1.f;
        CHECK( RegisterBoneBinding( bone, conflictingOffset, nextBoneIndex ) == BoneBindingStatus::CONFLICT );
        CHECK( bone._boneID == 0u );
        CHECK( bone._offsetMatrix.compare( offset, EPSILON_F32 ) );
        CHECK( nextBoneIndex == 1u );

        Bone lastBone{ "last", nullptr };
        U16 lastIndex = Config::MAX_BONE_COUNT_PER_NODE - 1u;
        CHECK( RegisterBoneBinding( lastBone, offset, lastIndex ) == BoneBindingStatus::REGISTERED );
        CHECK( lastBone._boneID == Config::MAX_BONE_COUNT_PER_NODE - 1u );

        Bone excessBone{ "excess", nullptr };
        CHECK( RegisterBoneBinding( excessBone, offset, lastIndex ) == BoneBindingStatus::LIMIT_EXCEEDED );
        CHECK( excessBone._boneID == Bone::INVALID_BONE_IDX );
        CHECK( lastIndex == Config::MAX_BONE_COUNT_PER_NODE );
    }

    TEST_CASE( "A bind pose that scales its vertices skins with matrices", "[mesh_import][animation]" )
    {
        using namespace Animation;
        using namespace DVDConverter::detail;

        // Bones own the children they are constructed with
        Bone root{ "root", nullptr };
        Bone* const joint = new Bone{ "joint", &root };

        JointTransform local;
        local._translation.set( 3.f, 45.f, -5.f );
        local._rotation.fromEuler( Angle::DEGREES_F( 20.f ), Angle::DEGREES_F( 70.f ), Angle::DEGREES_F( -35.f ) );
        joint->_localTransform = ToMatrix( local );
        joint->_offsetMatrix = joint->_localTransform.getInverse();
        joint->_boneID = 0u;
        CHECK_FALSE( BindPoseNeedsMatrixSkinning( root ) );

        // A scale above the joint that the inverse bind matrix does not undo, as when an exporter resizes the whole model
        JointTransform rootLocal;
        rootLocal._scale.set( 1.85f );
        root._localTransform = ToMatrix( rootLocal );
        CHECK( BindPoseNeedsMatrixSkinning( root ) );

        // The same scale, undone by the inverse bind matrix
        joint->_offsetMatrix = ( joint->_localTransform * root._localTransform ).getInverse();
        CHECK_FALSE( BindPoseNeedsMatrixSkinning( root ) );

        rootLocal._scale.set( -1.f, 1.f, 1.f );
        root._localTransform = ToMatrix( rootLocal );
        joint->_offsetMatrix = joint->_localTransform.getInverse();
        CHECK( BindPoseNeedsMatrixSkinning( root ) );

        // Only bones that move vertices count
        joint->_boneID = Bone::INVALID_BONE_IDX;
        CHECK_FALSE( BindPoseNeedsMatrixSkinning( root ) );
    }

    namespace
    {
        struct UnweldedGrid
        {
            vector<U32> _indices;
            vector<Import::SubMeshVertex> _vertices;
        };

        // Every triangle gets its own three vertices so the optimiser has to weld them back together.
        UnweldedGrid MakeUnweldedGrid( const U32 cellsPerSide, const bool rippledNormals = false )
        {
            UnweldedGrid grid{};
            const auto corner = [cellsPerSide, rippledNormals]( const U32 x, const U32 z )
            {
                Import::SubMeshVertex vertex{};
                vertex.position.set( to_F32( x ), 0.f, to_F32( z ) );
                if ( rippledNormals )
                {
                    // Smooth shading that varies across a geometrically flat surface, like a baked bevel or normal-smoothed hull.
                    float3 normal{ std::sin( to_F32( x ) * 2.f ), 1.f, std::cos( to_F32( z ) * 2.f ) };
                    normal.normalize();
                    vertex.normal = normal;
                }
                else
                {
                    vertex.normal.set( 0.f, 1.f, 0.f );
                }
                vertex.texcoord.set( to_F32( x ) / to_F32( cellsPerSide ), to_F32( z ) / to_F32( cellsPerSide ), 0.f );
                return vertex;
            };

            for ( U32 z = 0u; z < cellsPerSide; ++z )
            {
                for ( U32 x = 0u; x < cellsPerSide; ++x )
                {
                    for ( const auto& [cx, cz] : { std::pair{x, z}, std::pair{x, z + 1u}, std::pair{x + 1u, z},
                                                   std::pair{x + 1u, z}, std::pair{x, z + 1u}, std::pair{x + 1u, z + 1u} } )
                    {
                        grid._indices.push_back( to_U32( grid._vertices.size() ) );
                        grid._vertices.push_back( corner( cx, cz ) );
                    }
                }
            }

            return grid;
        }

        bool IsGridBorder( const float3& position, const U32 cellsPerSide )
        {
            const F32 edge = to_F32( cellsPerSide );
            return position.x == 0.f || position.z == 0.f || position.x == edge || position.z == edge;
        }
    }

    TEST_CASE( "Submesh optimisation welds vertices and builds a shrinking LoD chain", "[mesh_import]" )
    {
        constexpr U32 cellsPerSide = 64u;
        UnweldedGrid grid = MakeUnweldedGrid( cellsPerSide );
        const size_t sourceIndexCount = grid._indices.size();

        Import::SubMeshData subMesh{};
        DVDConverter::detail::OptimiseSubMeshGeometry( grid._indices, grid._vertices, subMesh );

        CHECK( subMesh._vertices.size() == SQUARED( cellsPerSide + 1u ) );
        REQUIRE( subMesh._lodCount == Import::MAX_LOD_LEVELS );
        CHECK( subMesh._indices[0].size() == sourceIndexCount );

        for ( U8 lod = 1u; lod < subMesh._lodCount; ++lod )
        {
            CAPTURE( lod );
            const size_t lodIndexCount = subMesh._indices[lod].size();
            CHECK( lodIndexCount > 0u );
            CHECK( lodIndexCount % 3u == 0u );
            CHECK( lodIndexCount < subMesh._indices[lod - 1u].size() );
        }
    }

    TEST_CASE( "Submesh LoDs keep open borders so neighbouring submeshes stay sealed", "[mesh_import]" )
    {
        constexpr U32 cellsPerSide = 64u;
        UnweldedGrid grid = MakeUnweldedGrid( cellsPerSide );

        Import::SubMeshData subMesh{};
        DVDConverter::detail::OptimiseSubMeshGeometry( grid._indices, grid._vertices, subMesh );
        REQUIRE( subMesh._lodCount > 1u );

        size_t borderVertexCount = 0u;
        for ( const Import::SubMeshVertex& vertex : subMesh._vertices )
        {
            borderVertexCount += IsGridBorder( vertex.position, cellsPerSide ) ? 1u : 0u;
        }
        REQUIRE( borderVertexCount == 4u * cellsPerSide );

        for ( U8 lod = 0u; lod < subMesh._lodCount; ++lod )
        {
            CAPTURE( lod );
            vector<bool> referenced( subMesh._vertices.size(), false );
            for ( const U32 index : subMesh._indices[lod] )
            {
                referenced[index] = true;
            }

            size_t referencedBorderCount = 0u;
            for ( size_t i = 0u; i < subMesh._vertices.size(); ++i )
            {
                referencedBorderCount += referenced[i] && IsGridBorder( subMesh._vertices[i].position, cellsPerSide ) ? 1u : 0u;
            }
            CHECK( referencedBorderCount == borderVertexCount );
        }
    }

    TEST_CASE( "Coarser submesh LoDs read a compact prefix of the shared vertex buffer", "[mesh_import]" )
    {
        UnweldedGrid grid = MakeUnweldedGrid( 64u );

        Import::SubMeshData subMesh{};
        DVDConverter::detail::OptimiseSubMeshGeometry( grid._indices, grid._vertices, subMesh );
        REQUIRE( subMesh._lodCount > 1u );

        for ( U8 lod = 0u; lod < subMesh._lodCount; ++lod )
        {
            CAPTURE( lod );
            const vector<U32>& indices = subMesh._indices[lod];
            vector<bool> referenced( subMesh._vertices.size(), false );
            U32 maxIndex = 0u;
            for ( const U32 index : indices )
            {
                referenced[index] = true;
                maxIndex = std::max( maxIndex, index );
            }

            const size_t uniqueCount = to_size( eastl::count( referenced.begin(), referenced.end(), true ) );
            CHECK( maxIndex + 1u == uniqueCount );
        }
    }

    TEST_CASE( "Submesh LoDs keep more triangles where simplification would distort shading", "[mesh_import]" )
    {
        constexpr U32 cellsPerSide = 64u;
        const auto totalLoDIndices = []( const Import::SubMeshData& subMesh )
        {
            // A level that was not generated renders with the previous one
            size_t total = 0u;
            size_t previous = 0u;
            for ( U8 lod = 0u; lod < Import::MAX_LOD_LEVELS; ++lod )
            {
                previous = lod < subMesh._lodCount ? subMesh._indices[lod].size() : previous;
                total += previous;
            }
            return total;
        };

        UnweldedGrid flatGrid = MakeUnweldedGrid( cellsPerSide );
        Import::SubMeshData flat{};
        DVDConverter::detail::OptimiseSubMeshGeometry( flatGrid._indices, flatGrid._vertices, flat );

        UnweldedGrid rippledGrid = MakeUnweldedGrid( cellsPerSide, true );
        Import::SubMeshData rippled{};
        DVDConverter::detail::OptimiseSubMeshGeometry( rippledGrid._indices, rippledGrid._vertices, rippled );

        REQUIRE( flat._lodCount == Import::MAX_LOD_LEVELS );
        CHECK( rippled._indices[0].size() == flat._indices[0].size() );
        CHECK( totalLoDIndices( rippled ) > totalLoDIndices( flat ) );
    }

    TEST_CASE( "Small submeshes skip automatic LoD generation", "[mesh_import]" )
    {
        UnweldedGrid grid = MakeUnweldedGrid( 8u );

        Import::SubMeshData subMesh{};
        DVDConverter::detail::OptimiseSubMeshGeometry( grid._indices, grid._vertices, subMesh );

        CHECK( subMesh._lodCount == 1u );
        CHECK( subMesh._indices[0].size() == 8u * 8u * 6u );
        CHECK( subMesh._indices[1].empty() );
        CHECK( subMesh._vertices.size() == 9u * 9u );
    }

    namespace
    {
        constexpr U32 CARD_ROWS = 12u;

        /// Upright square cards of different sizes on a grid, two triangles each. The triangles of a card share positions
        /// and no vertices, so only welding by position finds the card.
        Import::SubMeshData MakeCards( const U32 rows = CARD_ROWS )
        {
            Import::SubMeshData subMesh{};
            for ( U32 card = 0u; card < rows * rows; ++card )
            {
                const float3 centre{ to_F32( card % rows ) * 10.f, to_F32( ( card * 5u ) % 23u ) * 10.f, to_F32( card / rows ) * 10.f };
                const F32 halfSize = 0.5f + to_F32( ( card * 7u ) % 5u ) * 0.2f;
                const F32 corners[6][2] = { { -1.f, -1.f }, { 1.f, -1.f }, { 1.f, 1.f }, { -1.f, -1.f }, { 1.f, 1.f }, { -1.f, 1.f } };
                for ( const auto& corner : corners )
                {
                    Import::SubMeshVertex& vertex = subMesh._vertices.emplace_back();
                    vertex.position.set( centre.x + corner[0] * halfSize, centre.y + corner[1] * halfSize, centre.z );
                    vertex.normal.set( 0.f, 0.f, 1.f );
                    subMesh._indices[0].push_back( to_U32( subMesh._indices[0].size() ) );
                }
            }
            subMesh._lodCount = 1u;
            return subMesh;
        }

        F32 LevelArea( const Import::SubMeshData& subMesh, const U8 lod )
        {
            F32 area = 0.f;
            const vector<U32>& indices = subMesh._indices[lod];
            for ( size_t i = 0u; i < indices.size(); i += 3u )
            {
                const float3& corner = subMesh._vertices[indices[i]].position;
                area += Cross( subMesh._vertices[indices[i + 1u]].position - corner, subMesh._vertices[indices[i + 2u]].position - corner ).length() * 0.5f;
            }
            return area;
        }

        /// The grid cells of the cards a level draws. Cards scale about their centres, so a card stays in its cell.
        std::set<U32> LevelCards( const Import::SubMeshData& subMesh, const U8 lod )
        {
            std::set<U32> cards;
            for ( const U32 index : subMesh._indices[lod] )
            {
                const float3& position = subMesh._vertices[index].position;
                cards.insert( to_U32( std::lround( position.x / 10.f ) ) + to_U32( std::lround( position.z / 10.f ) ) * CARD_ROWS );
            }
            return cards;
        }
    }

    TEST_CASE( "Card levels are nested, keep the card area and leave LoD 0 alone", "[mesh_import][card_lod]" )
    {
        const Import::SubMeshData source  = MakeCards();
        Import::SubMeshData subMesh       = source;
        REQUIRE( Import::BuildCardLoDs( subMesh, 4.f ) == CARD_ROWS * CARD_ROWS );
        REQUIRE( subMesh._lodCount == Import::MAX_LOD_LEVELS );

        CHECK( subMesh._indices[0] == source._indices[0] );
        for ( size_t i = 0u; i < source._vertices.size(); ++i )
        {
            REQUIRE( subMesh._vertices[i].position == source._vertices[i].position );
        }

        for ( U8 lod = 1u; lod < subMesh._lodCount; ++lod )
        {
            CAPTURE( lod );
            const std::set<U32> finer = LevelCards( subMesh, lod - 1u );
            const std::set<U32> coarser = LevelCards( subMesh, lod );
            CHECK( coarser.size() == to_size( to_F32( CARD_ROWS * CARD_ROWS ) * Import::CARD_LOD_SHARES[lod] ) );
            CHECK( std::ranges::includes( finer, coarser ) );
            CHECK( LevelArea( subMesh, lod ) <= LevelArea( subMesh, 0u ) * 1.001f );
            CHECK( LevelArea( subMesh, lod ) >= LevelArea( subMesh, 0u ) * 0.98f );

            // No part of the crown thins out before the others
            std::array<U32, 4> cardsPerQuarter{};
            for ( const U32 card : coarser )
            {
                ++cardsPerQuarter[( card % CARD_ROWS < CARD_ROWS / 2u ? 0u : 1u ) + ( card / CARD_ROWS < CARD_ROWS / 2u ? 0u : 2u )];
            }
            CHECK( std::ranges::min( cardsPerQuarter ) * 6u >= coarser.size() );
        }

        Import::SubMeshData again = source;
        REQUIRE( Import::BuildCardLoDs( again, 4.f ) == CARD_ROWS * CARD_ROWS );
        for ( U8 lod = 1u; lod < subMesh._lodCount; ++lod )
        {
            CHECK( again._indices[lod] == subMesh._indices[lod] );
        }
    }

    TEST_CASE( "Fullness adds card area level by level", "[mesh_import][card_lod]" )
    {
        constexpr F32 FULLNESS = 1.9f;
        const Import::SubMeshData source = MakeCards();
        Import::SubMeshData plain = source;
        Import::SubMeshData full  = source;
        REQUIRE( Import::BuildCardLoDs( plain, 4.f ) > 0u );
        REQUIRE( Import::BuildCardLoDs( full, 4.f, FULLNESS ) > 0u );

        CHECK( full._indices[0] == source._indices[0] );
        const F32 sourceArea = LevelArea( source, 0u );
        for ( U8 lod = 1u; lod < full._lodCount; ++lod )
        {
            CAPTURE( lod );
            const std::set<U32> coarser = LevelCards( full, lod );
            CHECK( std::ranges::includes( LevelCards( full, lod - 1u ), coarser ) );
            CHECK( coarser.size() > LevelCards( plain, lod ).size() );
            CHECK( LevelArea( full, lod ) > LevelArea( full, lod - 1u ) );
        }
        CHECK( LevelArea( full, full._lodCount - 1u ) == Catch::Approx( sourceArea * FULLNESS ).epsilon( 0.02 ) );

        Import::SubMeshData fullest = source;
        REQUIRE( Import::BuildCardLoDs( fullest, 4.f, Import::MAX_CARD_LOD_FULLNESS * 2.f ) > 0u );
        CHECK( fullest._lodCount == Import::MAX_LOD_LEVELS );
        CHECK( fullest._indices[1].size() < source._indices[0].size() );
    }

    TEST_CASE( "Cards grow no further than the cap and LoD 0's box allow", "[mesh_import][card_lod]" )
    {
        Import::SubMeshData subMesh = MakeCards();
        const size_t sourceVertexCount = subMesh._vertices.size();
        float3 boxMin{ F32_MAX };
        float3 boxMax{ -F32_MAX };
        for ( const Import::SubMeshVertex& vertex : subMesh._vertices )
        {
            boxMin = Min( boxMin, vertex.position );
            boxMax = Max( boxMax, vertex.position );
        }

        REQUIRE( Import::BuildCardLoDs( subMesh, 1.f ) > 0u );
        // At a cap of 1 every kept card keeps its size
        const F32 cappedArea = LevelArea( subMesh, 3u );
        CHECK( cappedArea < LevelArea( subMesh, 0u ) * 0.5f );

        subMesh = MakeCards();
        REQUIRE( Import::BuildCardLoDs( subMesh, 4.f ) > 0u );
        CHECK( LevelArea( subMesh, 3u ) > cappedArea );
        for ( size_t i = sourceVertexCount; i < subMesh._vertices.size(); ++i )
        {
            for ( U8 axis = 0u; axis < 3u; ++axis )
            {
                REQUIRE( subMesh._vertices[i].position[axis] >= boxMin[axis] - 1e-3f );
                REQUIRE( subMesh._vertices[i].position[axis] <= boxMax[axis] + 1e-3f );
            }
        }
    }

    TEST_CASE( "A connected surface is not a card and keeps its simplified levels", "[mesh_import][card_lod]" )
    {
        UnweldedGrid grid = MakeUnweldedGrid( 64u );
        Import::SubMeshData subMesh{};
        DVDConverter::detail::OptimiseSubMeshGeometry( grid._indices, grid._vertices, subMesh );
        const vector<U32> coarsest = subMesh._indices[Import::MAX_LOD_LEVELS - 1u];
        const size_t vertexCount = subMesh._vertices.size();

        CHECK( Import::BuildCardLoDs( subMesh, 3.f ) == 0u );
        CHECK( subMesh._lodCount == Import::MAX_LOD_LEVELS );
        CHECK( subMesh._indices[Import::MAX_LOD_LEVELS - 1u] == coarsest );
        CHECK( subMesh._vertices.size() == vertexCount );
    }

    TEST_CASE( "A connected surface among cards keeps its simplified levels", "[mesh_import][card_lod]" )
    {
        constexpr size_t gridIndexCount = SQUARED( 64u ) * 6u;
        const Import::SubMeshData cards = MakeCards();

        for ( const size_t cardCount : { size_t{ 1u }, size_t{ CARD_ROWS * CARD_ROWS } } )
        {
            CAPTURE( cardCount );
            UnweldedGrid mixed = MakeUnweldedGrid( 64u );
            for ( size_t i = 0u; i < cardCount * 6u; ++i )
            {
                // Clear of the grid, which lies at a height of 0
                Import::SubMeshVertex vertex = cards._vertices[i];
                vertex.position.y += 10.f;
                mixed._indices.push_back( to_U32( mixed._vertices.size() ) );
                mixed._vertices.push_back( vertex );
            }

            Import::SubMeshData subMesh{};
            DVDConverter::detail::OptimiseSubMeshGeometry( mixed._indices, mixed._vertices, subMesh );
            REQUIRE( subMesh._lodCount == Import::MAX_LOD_LEVELS );

            const auto surfaceIndexCount = [&subMesh]( const U8 lod )
            {
                return to_size( std::ranges::count_if( subMesh._indices[lod], [&subMesh]( const U32 index ) { return subMesh._vertices[index].position.y == 0.f; } ) );
            };
            std::array<size_t, Import::MAX_LOD_LEVELS> simplified{};
            for ( U8 lod = 0u; lod < Import::MAX_LOD_LEVELS; ++lod )
            {
                simplified[lod] = surfaceIndexCount( lod );
            }
            REQUIRE( simplified[0] == gridIndexCount );
            REQUIRE( simplified[3] < gridIndexCount / 2u );

            CHECK( Import::BuildCardLoDs( subMesh, 3.f ) == cardCount );
            REQUIRE( subMesh._lodCount == Import::MAX_LOD_LEVELS );
            for ( U8 lod = 0u; lod < Import::MAX_LOD_LEVELS; ++lod )
            {
                CAPTURE( lod );
                CHECK( surfaceIndexCount( lod ) == simplified[lod] );
            }
        }
    }

    TEST_CASE( "Flat cards far from the origin get levels", "[mesh_import][card_lod]" )
    {
        constexpr F32 HEIGHT       = 100.001f;
        constexpr U32 CORNER_COUNT = 12u;
        F32 heightSum = 0.f;
        for ( U32 corner = 0u; corner < CORNER_COUNT; ++corner )
        {
            heightSum += HEIGHT;
        }
        // The average of equal heights rounds to just below them
        REQUIRE( heightSum / to_F32( CORNER_COUNT ) < HEIGHT );

        Import::SubMeshData subMesh{};
        for ( U32 card = 0u; card < 64u; ++card )
        {
            for ( U32 corner = 0u; corner < CORNER_COUNT; ++corner )
            {
                const F32 angle = to_F32( corner ) / to_F32( CORNER_COUNT ) * M_PI_MUL_2_f;
                const F32 x = to_F32( card % 8u ) + std::cos( angle ) * 0.3f;
                const F32 z = to_F32( card / 8u ) + std::sin( angle ) * 0.3f;
                subMesh._vertices.emplace_back().position.set( x * 0.125f, HEIGHT, z * 0.125f );
            }
            for ( U32 corner = 1u; corner + 1u < CORNER_COUNT; ++corner )
            {
                subMesh._indices[0].insert( subMesh._indices[0].end(), { card * CORNER_COUNT, card * CORNER_COUNT + corner, card * CORNER_COUNT + corner + 1u } );
            }
        }
        subMesh._lodCount = 1u;

        CHECK( Import::BuildCardLoDs( subMesh, 3.f ) == 64u );
        CHECK( subMesh._lodCount == Import::MAX_LOD_LEVELS );
        CHECK( std::ranges::all_of( subMesh._vertices, []( const Import::SubMeshVertex& vertex ) { return vertex.position.y == HEIGHT; } ) );
    }

    TEST_CASE( "Card settings change the geometry cache name only when they change the levels", "[mesh_import][card_lod][cooked_assets]" )
    {
        const auto read = []( const char* xml )
        {
            XML::Document document{ XML::KeyCase::INSENSITIVE };
            REQUIRE( document.parse( xml, XML::Whitespace::TRIM, "cardLoD" ) );
            return Import::ReadCardLoDSettings( document.root().child( "import" ), "cardLoD" );
        };

        CHECK( Import::CardLoDCacheSuffix( read( "<import version=\"1\"><scale>1</scale></import>" ) ).empty() );
        CHECK( Import::CardLoDCacheSuffix( read( "<import version=\"1\"><cardLoD maxScale=\"2\"/></import>" ) ).empty() );

        const Import::CardLoDSettings settings = read( "<import version=\"1\"><cardLoD maxScale=\"2\"><material>leaves</material><material>ivy</material></cardLoD></import>" );
        REQUIRE( settings._materials.size() == 2u );
        CHECK( settings._materials[0] == "ivy" );
        CHECK( settings._materials[1] == "leaves" );
        CHECK( settings._maxScale == 2.f );

        const string suffix = Import::CardLoDCacheSuffix( settings );
        CHECK_FALSE( suffix.empty() );
        CHECK( suffix == Import::CardLoDCacheSuffix( read( "<import version=\"1\"><cardLoD maxScale=\"2\"><material>ivy</material><material>leaves</material><material>ivy</material></cardLoD></import>" ) ) );
        CHECK( suffix != Import::CardLoDCacheSuffix( read( "<import version=\"1\"><cardLoD maxScale=\"3\"><material>ivy</material><material>leaves</material></cardLoD></import>" ) ) );
        CHECK( suffix != Import::CardLoDCacheSuffix( read( "<import version=\"1\"><cardLoD maxScale=\"2\"><material>ivy</material></cardLoD></import>" ) ) );

        const F32 fallbackScale = Import::CardLoDSettings{}._maxScale;
        CHECK( read( "<import version=\"1\"><cardLoD maxScale=\"0.5\"><material>ivy</material></cardLoD></import>" )._maxScale == fallbackScale );
        CHECK( read( "<import version=\"1\"><cardLoD maxScale=\"nan\"><material>ivy</material></cardLoD></import>" )._maxScale == fallbackScale );

        const Import::CardLoDSettings plain = read( "<import version=\"1\"><cardLoD><material>ivy</material></cardLoD></import>" );
        const Import::CardLoDSettings full  = read( "<import version=\"1\"><cardLoD fullness=\"1.5\"><material>ivy</material></cardLoD></import>" );
        CHECK( plain._fullness == 1.f );
        CHECK( full._fullness == 1.5f );
        CHECK( Import::CardLoDCacheSuffix( plain ) != Import::CardLoDCacheSuffix( full ) );
        CHECK( read( "<import version=\"1\"><cardLoD fullness=\"0.5\"><material>ivy</material></cardLoD></import>" )._fullness == 1.f );
        CHECK( read( "<import version=\"1\"><cardLoD fullness=\"nan\"><material>ivy</material></cardLoD></import>" )._fullness == 1.f );
        CHECK( read( "<import version=\"1\"><cardLoD fullness=\"3.5\"><material>ivy</material></cardLoD></import>" )._fullness == 1.f );
    }

    TEST_CASE( "Card settings leave the cache name of other import settings and the imported LoD 0 unchanged", "[mesh_import][card_lod][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath modelDir = getTemporaryDirectory() / ResourcePath{ "divide-card-lod-" + std::to_string( suffix ) };
        const ResourcePath cacheDir = getTemporaryDirectory() / ResourcePath{ "divide-card-lod-cache-" + std::to_string( suffix ) };
        REQUIRE( createDirectory( modelDir ) == FileError::NONE );
        REQUIRE( createDirectory( cacheDir ) == FileError::NONE );
        SCOPE_EXIT
        {
            DIVIDE_UNUSED( removeDirectory( modelDir ) );
            DIVIDE_UNUSED( removeDirectory( cacheDir ) );
        };

        string obj = "mtllib model.mtl\nvt 0 0\nvn 0 0 1\nusemtl leaves\n";
        for ( U32 card = 0u; card < 16u; ++card )
        {
            const F32 x = to_F32( card ) * 3.3f;
            obj += Util::StringFormat( "v {} 0 0\nv {} 0 0\nv {} 1 0\nf {}/1/1 {}/1/1 {}/1/1\n", x, x + 1.f, x, card * 3u + 1u, card * 3u + 2u, card * 3u + 3u );
        }
        constexpr const char* kMtl = "newmtl leaves\nKd 1 0 0\n";
        REQUIRE( writeFile( modelDir, "model.obj", obj.c_str(), obj.size(), FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( modelDir, "model.mtl", kMtl, std::strlen( kMtl ), FileType::BINARY ) == FileError::NONE );

        const ResourcePath previousGeometryCache = Paths::g_geometryCacheLocation;
        Paths::g_geometryCacheLocation = cacheDir;
        SCOPE_EXIT
        {
            Paths::g_geometryCacheLocation = previousGeometryCache;
        };

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            context.terminate();
        };
        REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );

        const auto import = [&context, &modelDir]( const char* settings )
        {
            if ( settings != nullptr )
            {
                REQUIRE( writeFile( modelDir, "model.obj.import.xml", settings, std::strlen( settings ), FileType::BINARY ) == FileError::NONE );
            }
            auto imported = std::make_unique<Import::ImportData>( modelDir, "model.obj" );
            REQUIRE( MeshImporter::TestHooks::LoadMeshDataFromFile( context, *imported ) );
            REQUIRE( imported->_subMeshData.size() == 1u );
            return imported;
        };

        const auto plain = import( nullptr );
        CHECK( plain->_cacheName.empty() );
        const auto settingsOnly = import( "<import version=\"1\"><scale>1</scale></import>" );
        CHECK( settingsOnly->_cacheName == "model.obj.normalized-v2-00000000-00000000-00000000-3f800000" );
        const auto cards = import( "<import version=\"1\"><cardLoD><material>leaves</material></cardLoD></import>" );
        CHECK( Import::FlatGeometryCacheFileName( *cards ) != Import::FlatGeometryCacheFileName( *settingsOnly ) );

        const Import::SubMeshData& before = plain->_subMeshData.front();
        const Import::SubMeshData& after  = cards->_subMeshData.front();
        CHECK( before._lodCount == 1u );
        CHECK( after._lodCount == Import::MAX_LOD_LEVELS );
        CHECK( after._indices[0] == before._indices[0] );
        CHECK( after._minPos == before._minPos );
        CHECK( after._maxPos == before._maxPos );
        REQUIRE( after._vertices.size() > before._vertices.size() );
        for ( size_t i = 0u; i < before._vertices.size(); ++i )
        {
            REQUIRE( after._vertices[i].position == before._vertices[i].position );
            REQUIRE( after._vertices[i].normal == before._vertices[i].normal );
        }
    }

    namespace
    {
        /// A uniquely named folder under the system temp directory, removed with everything in it
        struct ScopedImportDirectory
        {
            ScopedImportDirectory()
                : _path( getTemporaryDirectory() / Util::StringFormat( "divide-mesh-import-{}", std::chrono::steady_clock::now().time_since_epoch().count() ) )
            {
                REQUIRE( createDirectory( _path ) == FileError::NONE );
            }

            ~ScopedImportDirectory()
            {
                CHECK( removeDirectory( _path ) == FileError::NONE );
            }

            ScopedImportDirectory( const ScopedImportDirectory& ) = delete;
            ScopedImportDirectory& operator=( const ScopedImportDirectory& ) = delete;

            ResourcePath _path;
        };

        void WriteTestFile( const ResourcePath& directory, const std::string_view name, const std::span<const Byte> content )
        {
            REQUIRE( createDirectory( directory ) == FileError::NONE );
            const std::span<const Byte> parts[]{ content };
            REQUIRE( writeFileReplacing( directory, name, parts ) == FileError::NONE );
        }

        constexpr Byte g_pngBytes[]{ Byte{ 0x89 }, Byte{ 'P' }, Byte{ 'N' }, Byte{ 'G' }, Byte{ 0x0D }, Byte{ 0x0A }, Byte{ 0x1A }, Byte{ 0x0A }, Byte{ 1 }, Byte{ 2 }, Byte{ 3 } };
    }

    TEST_CASE( "Texture URIs are percent-decoded and malformed escapes are kept", "[mesh_import][materials]" )
    {
        using DVDConverter::detail::DecodeURI;

        CHECK( DecodeURI( "glTF%20Logo%20With%20Spaces.png" ) == "glTF Logo With Spaces.png" );
        CHECK( DecodeURI( "%41%6a.png" ) == "Aj.png" );
        CHECK( DecodeURI( "plain/path.png" ) == "plain/path.png" );
        CHECK( DecodeURI( "100%.png" ) == "100%.png" );
        CHECK( DecodeURI( "bad%zzescape%2" ) == "bad%zzescape%2" );
        CHECK( DecodeURI( "" ).empty() );
    }

    TEST_CASE( "An embedded image is named after its bytes before its label", "[mesh_import][materials]" )
    {
        using DVDConverter::detail::EmbeddedImageExtension;

        constexpr Byte jpg[]{ Byte{ 0xFF }, Byte{ 0xD8 }, Byte{ 0xFF }, Byte{ 0xE0 } };
        constexpr Byte ktx2[]{ Byte{ 0xAB }, Byte{ 'K' }, Byte{ 'T' }, Byte{ 'X' }, Byte{ ' ' }, Byte{ '2' }, Byte{ '0' }, Byte{ 0xBB } };
        constexpr Byte webp[]{ Byte{ 'R' }, Byte{ 'I' }, Byte{ 'F' }, Byte{ 'F' }, Byte{ 0 }, Byte{ 0 }, Byte{ 0 }, Byte{ 0 }, Byte{ 'W' }, Byte{ 'E' }, Byte{ 'B' }, Byte{ 'P' } };
        constexpr Byte unknown[]{ Byte{ 1 }, Byte{ 2 }, Byte{ 3 }, Byte{ 4 } };

        CHECK( EmbeddedImageExtension( "jpg", g_pngBytes ) == "png" );
        CHECK( EmbeddedImageExtension( "", jpg ) == "jpg" );
        CHECK( EmbeddedImageExtension( "png", ktx2 ) == "ktx2" );
        CHECK( EmbeddedImageExtension( "", webp ) == "webp" );
        CHECK( EmbeddedImageExtension( "TGA", unknown ) == "tga" );
        CHECK( EmbeddedImageExtension( "", unknown ).empty() );
        CHECK( EmbeddedImageExtension( "../x", unknown ).empty() );
    }

    TEST_CASE( "A model's textures are found next to the model file at the authored path", "[mesh_import][materials]" )
    {
        using namespace DVDConverter::detail;

        const ScopedImportDirectory directory;
        const ResourcePath modelDirectory = directory._path / "Model" / "glTF";
        WriteTestFile( modelDirectory, "base.png", g_pngBytes );
        WriteTestFile( modelDirectory / "images", "with space.png", g_pngBytes );

        TextureSearch search
        {
            ._modelDirectory = modelDirectory,
            ._textureFolderName = ResourcePath{ "glTF" },
            ._embeddedDirectory = directory._path / "embedded"
        };

        ResourcePath path;
        string name;

        SECTION( "A file beside the model" )
        {
            REQUIRE( FindTextureFile( nullptr, search, "base.png", path, name ) );
            CHECK( path == modelDirectory );
            CHECK( name == "base.png" );
        }

        SECTION( "A sub-folder and an escaped name keep the case the model authored" )
        {
            REQUIRE( FindTextureFile( nullptr, search, "images/with%20space.png", path, name ) );
            CHECK( path == modelDirectory / "images" );
            CHECK( name == "with space.png" );

            REQUIRE( FindTextureFile( nullptr, search, "images\\with space.png", path, name ) );
            CHECK( path == modelDirectory / "images" );
            CHECK( name == "with space.png" );
        }

        SECTION( "A missing file is reported, not invented" )
        {
            CHECK_FALSE( FindTextureFile( nullptr, search, "divide-test-missing-texture.png", path, name ) );
            CHECK( name.empty() );
        }
    }

    TEST_CASE( "Embedded image folders are short and unique per model path", "[mesh_import][materials]" )
    {
        using DVDConverter::detail::EmbeddedImageDirectory;

        const ResourcePath first = EmbeddedImageDirectory( "set/A/glTF-Binary/Model.glb", "Model.glb" );
        const ResourcePath second = EmbeddedImageDirectory( "set/B/glTF-Binary/Model.glb", "Model.glb" );

        CHECK( first != second );
        CHECK( first == EmbeddedImageDirectory( "set/A/glTF-Binary/Model.glb", "Model.glb" ) );
        const auto firstFile = splitPathToNameAndLocation( first );
        CHECK( firstFile._fileName.length() == std::string_view{ "model.glb-" }.size() + 16u );
        CHECK( std::string_view{ firstFile._fileName.c_str(), 10u } == "model.glb-" );
    }

    TEST_CASE( "An image stored inside a model file is written once to the embedded folder", "[mesh_import][materials]" )
    {
        using namespace DVDConverter::detail;

        const ScopedImportDirectory directory;

        aiScene scene;
        scene.mNumTextures = 2u;
        scene.mTextures = new aiTexture*[2u];
        for ( U32 i = 0u; i < 2u; ++i )
        {
            aiTexture* texture = new aiTexture();
            texture->mHeight = 0u;
            texture->mWidth = to_U32( std::size( g_pngBytes ) );
            texture->pcData = new aiTexel[( std::size( g_pngBytes ) + sizeof( aiTexel ) - 1u ) / sizeof( aiTexel )];
            std::memcpy( texture->pcData, g_pngBytes, std::size( g_pngBytes ) );
            scene.mTextures[i] = texture;
        }

        TextureSearch search
        {
            ._modelDirectory = directory._path,
            ._textureFolderName = ResourcePath{ "unused" },
            ._embeddedDirectory = directory._path / "Model.glb.embedded"
        };

        ResourcePath path;
        string name;
        REQUIRE( FindTextureFile( &scene, search, "*1", path, name ) );
        CHECK( path == search._embeddedDirectory );
        CHECK( name == "1.png" );
        REQUIRE( fileExists( path, name ) );
        CHECK_FALSE( fileExists( path, "0.png" ) );

        Byte content[std::size( g_pngBytes )]{};
        size_t contentSize = std::size( content );
        REQUIRE( readFile( path, name, FileType::BINARY, content, contentSize ) == FileError::NONE );
        CHECK( contentSize == std::size( g_pngBytes ) );
        CHECK( std::equal( std::begin( content ), std::end( content ), std::begin( g_pngBytes ) ) );

        // A second reference in the same import reuses the file: removing it shows nothing writes it again.
        REQUIRE( deleteFile( path, name ) == FileError::NONE );
        REQUIRE( FindTextureFile( &scene, search, "*1", path, name ) );
        CHECK_FALSE( fileExists( path, name ) );

        SECTION( "An uncompressed embedded image is not supported" )
        {
            scene.mTextures[0]->mHeight = 1u;
            CHECK_FALSE( FindTextureFile( &scene, search, "*0", path, name ) );
        }
    }

    TEST_CASE( "Normals and tangents are imported as unit vectors with a fallback for degenerate input", "[mesh_import]" )
    {
        using DVDConverter::detail::UnitOrFallback;

        const float3 scaled = UnitOrFallback( float3{ 0.f, 3.f, 4.f }, WORLD_Y_AXIS );
        CHECK( COMPARE( scaled.x, 0.f ) );
        CHECK( COMPARE( scaled.y, 0.6f ) );
        CHECK( COMPARE( scaled.z, 0.8f ) );

        CHECK( UnitOrFallback( float3{ 0.f, 0.f, 0.f }, WORLD_Y_AXIS ) == WORLD_Y_AXIS );
        CHECK( UnitOrFallback( float3{ std::numeric_limits<F32>::quiet_NaN(), 0.f, 0.f }, WORLD_X_AXIS ) == WORLD_X_AXIS );
        CHECK( UnitOrFallback( float3{ std::numeric_limits<F32>::infinity(), 0.f, 0.f }, WORLD_X_AXIS ) == WORLD_X_AXIS );

        const float3 nearlyUnit = UnitOrFallback( float3{ 1.0001f, 0.f, 0.f }, WORLD_Y_AXIS );
        CHECK( nearlyUnit.x <= 1.f );
    }

    TEST_CASE( "The tangent frame's handedness survives the import and the vertex packing", "[mesh_import]" )
    {
        using DVDConverter::detail::TangentHandedness;

        const float3 normal = WORLD_Z_AXIS;
        const float3 tangent = WORLD_X_AXIS;
        const float3 bitangent = Cross( normal, tangent );

        CHECK( TangentHandedness( normal, tangent, bitangent ) == 1.f );
        CHECK( TangentHandedness( normal, tangent, bitangent * -1.f ) == -1.f );

        for ( const F32 handedness : { 1.f, -1.f } )
        {
            const F32 packed = VertexBuffer::PackTangent( tangent, handedness );
            float3 unpacked;
            CHECK( VertexBuffer::UnpackTangent( packed, unpacked ) == handedness );
            CHECK( unpacked.x > 0.98f );
            CHECK( std::abs( unpacked.y ) < 0.02f );
            CHECK( std::abs( unpacked.z ) < 0.02f );
        }

        // A tangent pointing along -X packs to a small magnitude: the sign bit must still carry the handedness.
        float3 unpacked;
        CHECK( VertexBuffer::UnpackTangent( VertexBuffer::PackTangent( float3{ -1.f, 0.f, 0.f }, -1.f ), unpacked ) == -1.f );
        CHECK( unpacked.x < -0.98f );
    }

    TEST_CASE( "A tangent-less submesh stores a tangent that stays off its normal after packing", "[mesh_import]" )
    {
        using DVDConverter::detail::DefaultTangentFor;

        // +X and -X normals: a fixed +X filler packs to the same bytes as the +X normal and collapses the shader's tangent frame
        for ( const float3& normal : { WORLD_X_AXIS, float3{ -1.f, 0.f, 0.f }, WORLD_Y_AXIS, WORLD_Z_AXIS, float3{ 0.6f, 0.f, 0.8f } } )
        {
            float3 decodedNormal = Util::UNPACK_VEC3( Util::PACK_VEC3( normal ) );
            decodedNormal.normalize();

            float3 decodedTangent;
            CHECK( VertexBuffer::UnpackTangent( VertexBuffer::PackTangent( DefaultTangentFor( normal ), 1.f ), decodedTangent ) == 1.f );
            decodedTangent.normalize();
            CHECK( std::abs( Dot( decodedTangent, decodedNormal ) ) < 0.05f );
        }

        // Away from +X the stored tangent is the shader's default +X tangent projected off the normal
        const float3 tangent = DefaultTangentFor( WORLD_Z_AXIS );
        CHECK( tangent.x > 0.99f );
    }

    TEST_CASE( "Faces that need the opposite handedness on a corner share one split vertex", "[mesh_import]" )
    {
        // A fan around corner 0: the first face keeps the UV orientation, the next two mirror it
        vector<Import::SubMeshVertex> vertices( 5u );
        const float2 positions[5]{ { 0.f, 0.f }, { 1.f, 0.f }, { 0.f, 1.f }, { -1.f, 0.f }, { 0.f, -1.f } };
        const float2 uvs[5]{ { 0.f, 0.f }, { 1.f, 0.f }, { 0.f, 1.f }, { 1.f, 0.f }, { 0.f, -1.f } };
        for ( size_t v = 0u; v < vertices.size(); ++v )
        {
            vertices[v].position.set( positions[v].x, positions[v].y, 0.f );
            vertices[v].normal.set( 0.f, 0.f, 1.f );
            vertices[v].texcoord.set( uvs[v].x, uvs[v].y, 0.f );
        }
        vector<U32> indices{ 0u, 1u, 2u, 0u, 2u, 3u, 0u, 3u, 4u };

        DVDConverter::detail::GenerateTangents( vertices, indices, 0u, UVTransform{} );

        CHECK( indices[3] == indices[6] );
        CHECK( indices[0] != indices[3] );
        CHECK( vertices[indices[3]].tangent.w == vertices[indices[6]].tangent.w );
        CHECK( vertices[indices[0]].tangent.w != vertices[indices[3]].tangent.w );
    }

    TEST_CASE( "A vertex split for opposite tangent handedness keeps its bone indices and weights", "[mesh_import]" )
    {
        Import::ImportData importData( ResourcePath{}, "" );
        importData._skeleton = std::make_unique<Bone>( "lower", nullptr );
        importData._skeleton->_boneID = 0u;
        Bone* upperBone = new Bone( "upper", importData._skeleton.get() );
        upperBone->_boneID = 1u;

        // Two triangles share the edge (1,0)-(0,1); the second mirrors U, so both shared corners need a split.
        aiMesh mesh;
        mesh.mNumVertices = 4u;
        mesh.mVertices = new aiVector3D[4u]{ { 0.f, 0.f, 0.f }, { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 1.f, 1.f, 0.f } };
        mesh.mNormals = new aiVector3D[4u]{ { 0.f, 0.f, 1.f }, { 0.f, 0.f, 1.f }, { 0.f, 0.f, 1.f }, { 0.f, 0.f, 1.f } };
        mesh.mTextureCoords[0] = new aiVector3D[4u]{ { 0.f, 0.f, 0.f }, { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 0.f } };
        mesh.mNumUVComponents[0] = 2u;
        mesh.mNumFaces = 2u;
        mesh.mFaces = new aiFace[2u];
        constexpr U32 faceIndices[2][3]{ { 0u, 1u, 2u }, { 1u, 3u, 2u } };
        for ( U32 f = 0u; f < 2u; ++f )
        {
            mesh.mFaces[f].mNumIndices = 3u;
            mesh.mFaces[f].mIndices = new unsigned int[3u]{ faceIndices[f][0], faceIndices[f][1], faceIndices[f][2] };
        }

        // The lower vertices (y = 0) follow "lower", the upper ones "upper"
        mesh.mNumBones = 2u;
        mesh.mBones = new aiBone*[2u];
        constexpr const char* boneNames[2]{ "lower", "upper" };
        constexpr U32 boneVertices[2][2]{ { 0u, 1u }, { 2u, 3u } };
        for ( U32 b = 0u; b < 2u; ++b )
        {
            mesh.mBones[b] = new aiBone();
            mesh.mBones[b]->mName = aiString( boneNames[b] );
            mesh.mBones[b]->mNumWeights = 2u;
            mesh.mBones[b]->mWeights = new aiVertexWeight[2u]{ { boneVertices[b][0], 1.f }, { boneVertices[b][1], 1.f } };
        }

        Import::SubMeshData subMesh{};
        DVDConverter::detail::LoadSubMeshGeometry( &mesh, subMesh, importData );

        // Both shared corners were split, and the copies survive the weld because their tangents differ
        REQUIRE( subMesh._vertices.size() == 6u );
        for ( const Import::SubMeshVertex& vertex : subMesh._vertices )
        {
            CAPTURE( vertex.position.x, vertex.position.y );
            CHECK( vertex.weightCount == 1u );
            CHECK( vertex.weights.x == 1.f );
            CHECK( vertex.indices.x == (vertex.position.y > 0.5f ? 1u : 0u) );
        }
    }

    TEST_CASE( "Only glTF primitives without bones get flat normals", "[mesh_import]" )
    {
        using DVDConverter::detail::UseFlatNormals;

        aiScene scene;
        scene.mNumMeshes = 2u;
        scene.mMeshes = new aiMesh*[2u];
        scene.mMeshes[0] = new aiMesh();
        scene.mMeshes[1] = new aiMesh();

        CHECK( UseFlatNormals( scene, true ) );
        CHECK_FALSE( UseFlatNormals( scene, false ) );

        // Assimp's flat-normal step would drop the weights of this skinned primitive.
        scene.mMeshes[1]->mNumBones = 1u;
        scene.mMeshes[1]->mBones = new aiBone*[1u];
        scene.mMeshes[1]->mBones[0] = new aiBone();
        CHECK_FALSE( UseFlatNormals( scene, true ) );

        // With authored normals nothing is generated, so the skin does not matter.
        scene.mMeshes[1]->mNumVertices = 1u;
        scene.mMeshes[1]->mNormals = new aiVector3D[1u];
        CHECK( UseFlatNormals( scene, true ) );
    }

    TEST_CASE( "glTF specular and IOR factors import as authored and the specular-strength texture is not a Phong map", "[mesh_import][materials]" )
    {
        using namespace DVDConverter::detail;

        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedImportDirectory directory;
        WriteTestFile( directory._path, "strength.png", g_pngBytes );

        aiScene scene{};
        scene.mNumMaterials = 1u;
        scene.mMaterials = new aiMaterial*[1u]{ new aiMaterial{} };
        aiMaterial& source = *scene.mMaterials[0];

        const aiString alphaMode{ "OPAQUE" };
        source.AddProperty( &alphaMode, AI_MATKEY_GLTF_ALPHAMODE );
        const I32 shadingModel = aiShadingMode_PBR_BRDF;
        source.AddProperty( &shadingModel, 1, AI_MATKEY_SHADING_MODEL );
        const F32 metallic = 0.f;
        source.AddProperty( &metallic, 1, AI_MATKEY_METALLIC_FACTOR );

        TextureSearch search
        {
            ._modelDirectory = directory._path,
            ._textureFolderName = ResourcePath{ "glTF" },
            ._embeddedDirectory = directory._path / "embedded"
        };

        SECTION( "A material without the extensions keeps the defaults that give an F0 of 0.04" )
        {
            Import::MaterialData material{};
            LoadSubMeshMaterial( material, &scene, search, 0u, "plain", GeometryFormat::GLTF, false );
            CHECK( material.dielectricSpecularColour() == FColour3{ 1.f, 1.f, 1.f } );
            CHECK( material.dielectricSpecularFactor() == 1.f );
            CHECK( material.ior() == 1.5f );
        }
        SECTION( "Colours above 1, a factor of 0 and a high IOR are kept unclamped" )
        {
            const aiColor4D specularColour{ 25.f, 5.441f, 0.f, 1.f };
            source.AddProperty( &specularColour, 1, AI_MATKEY_COLOR_SPECULAR );
            const F32 specularFactor = 0.f;
            source.AddProperty( &specularFactor, 1, AI_MATKEY_SPECULAR_FACTOR );
            const F32 ior = 2.42f;
            source.AddProperty( &ior, 1, AI_MATKEY_REFRACTI );
            const aiString strengthTexture{ "strength.png" };
            source.AddProperty( &strengthTexture, AI_MATKEY_TEXTURE( aiTextureType_SPECULAR, 0 ) );

            Import::MaterialData material{};
            LoadSubMeshMaterial( material, &scene, search, 0u, "specular", GeometryFormat::GLTF, false );
            CHECK( material.shadingMode() == ShadingMode::PBR_MR );
            CHECK( material.dielectricSpecularColour() == FColour3{ 25.f, 5.441f, 0.f } );
            CHECK( material.dielectricSpecularFactor() == 0.f );
            CHECK( material.ior() == 2.42f );
            CHECK( material._textures[to_base( TextureSlot::SPECULAR )].textureName().empty() );
        }
    }

    TEST_CASE( "An imported material keeps its alpha mode and its index through the geometry cache", "[mesh_import][materials]" )
    {
        CHECK( Import::AlphaModeFromGLTF( "OPAQUE" ) == Import::AlphaMode::SOLID );
        CHECK( Import::AlphaModeFromGLTF( "MASK" ) == Import::AlphaMode::CUTOUT );
        CHECK( Import::AlphaModeFromGLTF( "BLEND" ) == Import::AlphaMode::BLENDED );
        CHECK( Import::AlphaModeFromGLTF( "" ) == Import::AlphaMode::SOLID );

        Import::MaterialData saved;
        saved.name( "DielectricSpheresMat" );
        saved.alphaMode( Import::AlphaMode::CUTOUT );
        saved.index( 2u );

        ByteBuffer buffer;
        REQUIRE( saved.serialize( buffer ) );

        Import::MaterialData loaded;
        REQUIRE( loaded.deserialize( buffer ) );
        CHECK( loaded.alphaMode() == Import::AlphaMode::CUTOUT );
        CHECK( loaded.index() == 2u );
        CHECK( loaded.name() == saved.name() );
    }

    TEST_CASE( "A transmissive material keeps its factor through the geometry cache", "[mesh_import][materials][transmission]" )
    {
        Import::MaterialData saved;
        saved.transmission( 0.3f );

        ByteBuffer buffer;
        REQUIRE( saved.serialize( buffer ) );

        Import::MaterialData loaded;
        REQUIRE( loaded.deserialize( buffer ) );
        CHECK( loaded.transmission() == 0.3f );
    }

    namespace
    {
        // A point through the material-space affine
        float2 ApplyAffine( const UVAffine& affine, const float2& uv )
        {
            return float2{ affine._row0.x * uv.x + affine._row0.y * uv.y + affine._row0.z,
                           affine._row1.x * uv.x + affine._row1.y * uv.y + affine._row1.z };
        }

        // glTF 2.0 KHR_texture_transform: translation * rotation * scale, in glTF UV space (V down), with the rotation
        // matrix [cos sin; -sin cos] (row-major) that the TextureTransformTest sample's markers confirm
        float2 ApplyGLTFTransform( const UVTransform& transform, const float2& gltfUV )
        {
            const D64 c = std::cos( to_D64( transform._rotation ) );
            const D64 s = std::sin( to_D64( transform._rotation ) );
            const D64 u = to_D64( transform._scale.x ) * gltfUV.x;
            const D64 v = to_D64( transform._scale.y ) * gltfUV.y;
            return float2{ to_F32( c * u + s * v + transform._offset.x ), to_F32( -s * u + c * v + transform._offset.y ) };
        }

        // What Assimp 6.0.5's glTF2Importer stores for a KHR_texture_transform (glTF2Importer.cpp, SetMaterialTextureProperty)
        void EncodeAsAssimpGLTF( const UVTransform& authored, float2& translationOut, float2& scalingOut, F32& rotationOut )
        {
            scalingOut = authored._scale;
            rotationOut = -authored._rotation;
            const F32 rcos = std::cos( -rotationOut );
            const F32 rsin = std::sin( -rotationOut );
            translationOut.x = (0.5f * scalingOut.x) * (-rcos + rsin + 1.f) + authored._offset.x;
            translationOut.y = ((0.5f * scalingOut.y) * (rsin + rcos - 1.f)) + 1.f - scalingOut.y - authored._offset.y;
        }

        void CheckSameTransform( const UVTransform& lhs, const UVTransform& rhs )
        {
            CHECK( lhs._offset.x == Catch::Approx( rhs._offset.x ).margin( 1e-6 ) );
            CHECK( lhs._offset.y == Catch::Approx( rhs._offset.y ).margin( 1e-6 ) );
            CHECK( lhs._scale.x == rhs._scale.x );
            CHECK( lhs._scale.y == rhs._scale.y );
            CHECK( lhs._rotation == Catch::Approx( rhs._rotation ).margin( 1e-7 ) );
            CHECK( lhs._space == rhs._space );
        }
    }

    TEST_CASE( "A UV transform maps material UVs the way KHR_texture_transform maps glTF UVs", "[mesh_import][materials][uv_transform]" )
    {
        SECTION( "A hand-computed case: offset (0.5, 0), a quarter turn, scale (2, 1)" )
        {
            const UVTransform transform{ ._offset = { 0.5f, 0.f }, ._scale = { 2.f, 1.f }, ._rotation = to_F32( M_PI_DIV_2 ) };
            // glTF UV (0.25, 0.25) scales to (0.5, 0.25), turns to (0.25, -0.5) and moves to (0.75, -0.5).
            // Material UVs flip V, so (0.25, 0.75) must land on (0.75, 1.5).
            const float2 result = ApplyAffine( ToAffine( transform ), float2{ 0.25f, 0.75f } );
            CHECK( result.x == Catch::Approx( 0.75f ).margin( 1e-6 ) );
            CHECK( result.y == Catch::Approx( 1.5f ).margin( 1e-6 ) );
        }

        SECTION( "TextureTransformTest's arrows point at its green markers" )
        {
            // The sample's quads span glTF UV (0, 0) to (1, 1) over local XY (-0.5, 0.5) to (0.5, -0.5), so a marker at local
            // (x, y) shows glTF UV (x + 0.5, 0.5 - y). Untransformed, the arrow tip sits under the yellow marker, at local
            // (0.28, -0.28). The transform must bring the tip under the green marker of the Rotation and All quads.
            const auto materialUV = []( const F32 x, const F32 y )
            {
                return float2{ x + 0.5f, 1.f - (0.5f - y) };
            };
            const float2 tip = materialUV( 0.28f, -0.28f );
            const std::tuple<UVTransform, float2> quads[]
            {
                { UVTransform{ ._rotation = 0.39269908169872414f }, materialUV( -0.08f, -0.52f ) },
                { UVTransform{ ._offset = { -0.2f, -0.1f }, ._scale = { 1.5f, 1.5f }, ._rotation = 0.3f }, materialUV( -0.07f, -0.25f ) },
                { UVTransform{ ._scale = { 1.5f, 1.5f } }, materialUV( 0.02f, -0.02f ) }
            };
            for ( const auto& [transform, green] : quads )
            {
                const float2 shown = ApplyAffine( ToAffine( transform ), green );
                CHECK( shown.x == Catch::Approx( tip.x ).margin( 0.05 ) );
                CHECK( shown.y == Catch::Approx( tip.y ).margin( 0.05 ) );
            }
        }

        SECTION( "The identity transform is the identity affine, exactly" )
        {
            const UVTransform identity{};
            CHECK( identity.isIdentity() );
            const UVAffine affine = ToAffine( identity );
            CHECK( affine._row0 == float3{ 1.f, 0.f, 0.f } );
            CHECK( affine._row1 == float3{ 0.f, 1.f, 0.f } );
        }

        SECTION( "Arbitrary transforms match the glTF formula with V flipped on both sides" )
        {
            const UVTransform transforms[]
            {
                { ._offset = { -0.2f, -0.1f }, ._scale = { 1.5f, 1.5f }, ._rotation = 0.3f },
                { ._offset = { -0.8635584f, 1.12502563f }, ._scale = { 3.f, 3.f }, ._rotation = 0.08726647f },
                { ._offset = { 0.f, 0.f }, ._scale = { 30.f, -30.f }, ._rotation = 0.f },
                { ._offset = { 0.25f, -2.f }, ._scale = { 0.5f, 4.f }, ._rotation = -2.5f }
            };
            const float2 uvs[] { { 0.f, 0.f }, { 1.f, 0.f }, { 0.3f, 0.9f }, { -1.25f, 2.5f } };

            for ( const UVTransform& transform : transforms )
            {
                CHECK_FALSE( transform.isIdentity() );
                for ( const float2& uv : uvs )
                {
                    const float2 expectedGLTF = ApplyGLTFTransform( transform, float2{ uv.x, 1.f - uv.y } );
                    const float2 result = ApplyAffine( ToAffine( transform ), uv );
                    CHECK( result.x == Catch::Approx( expectedGLTF.x ).margin( 1e-5 ) );
                    CHECK( result.y == Catch::Approx( 1.f - expectedGLTF.y ).margin( 1e-5 ) );
                }
            }
        }
    }

    TEST_CASE( "Assimp's glTF UV transform converts back to the authored values", "[mesh_import][materials][uv_transform]" )
    {
        const UVTransform authored[]
        {
            { ._offset = { 0.5f, 0.f } },
            { ._offset = { 0.5f, 0.5f } },
            { ._rotation = 0.39269908169872414f },
            { ._scale = { 1.5f, 1.5f } },
            { ._offset = { -0.2f, -0.1f }, ._scale = { 1.5f, 1.5f }, ._rotation = 0.3f },
            { ._offset = { -3.f, 3.f }, ._scale = { 7.f, 7.f } },
            { ._scale = { 30.f, -30.f } }
        };

        for ( const UVTransform& transform : authored )
        {
            float2 translation{}, scaling{};
            F32 rotation = 0.f;
            EncodeAsAssimpGLTF( transform, translation, scaling, rotation );
            CheckSameTransform( UVTransformFromAssimpGLTF( translation, scaling, rotation ), transform );
        }
    }

    TEST_CASE( "Assimp's UV transform for other formats keeps the meaning its bake step gave it", "[mesh_import][materials][uv_transform]" )
    {
        // TextureTransformStep: uv' = 0.5 + S * R(rotation) * (uv + translation - 0.5), after PreProcessUVTransform took whole
        // multiples of pi off angles past a full turn and added 4 pi to negative ones; it rotates only past half a degree
        const auto bake = []( const float2& translation, const float2& scaling, const F32 rotation, const float2& uv )
        {
            F32 normalised = rotation;
            if ( rotation != 0.f )
            {
                normalised -= to_F32( to_I32( rotation / to_F32( M_PI * 2.0 ) ) ) * to_F32( M_PI );
                if ( normalised < 0.f )
                {
                    normalised += to_F32( M_PI * 4.0 );
                }
            }
            const D64 angle = normalised > to_F32( 0.5 * M_PI / 180.0 ) ? to_D64( normalised ) : 0.0;
            const D64 x = uv.x + translation.x - 0.5;
            const D64 y = uv.y + translation.y - 0.5;
            return float2{ to_F32( 0.5 + scaling.x * (std::cos( angle ) * x - std::sin( angle ) * y) ),
                           to_F32( 0.5 + scaling.y * (std::sin( angle ) * x + std::cos( angle ) * y) ) };
        };

        const std::tuple<float2, float2, F32, bool> cases[]
        {
            { float2{ 0.25f, -0.5f }, float2{ 4.f, 2.f }, 0.f, true },
            { float2{ 0.1f, 0.2f }, float2{ 3.f, 3.f }, 0.7f, true },
            { float2{ 0.1f, 0.2f }, float2{ 3.f, 3.f }, -0.7f, true },   // negative rotations move up by 4 pi
            { float2{ 0.1f, 0.2f }, float2{ 2.f, 2.f }, 7.f, true },     // past a full turn, the step took off pi, not 2 pi
            { float2{ 0.f, 0.f }, float2{ 1.f, 1.f }, 0.005f, true },    // rotations under half a degree are ignored
            { float2{ 0.f, 0.f }, float2{ 1.f, 1.f }, -0.005f, true },   // but small negative ones are not
            { float2{ 0.1f, 0.2f }, float2{ 3.f, 1.f }, 0.7f, false }    // a shear glTF cannot express
        };
        const float2 uvs[] { { 0.f, 0.f }, { 1.f, 0.f }, { 0.3f, 0.9f }, { -1.25f, 2.5f } };

        for ( const auto& [translation, scaling, rotation, exact] : cases )
        {
            CAPTURE( translation.x, translation.y, scaling.x, scaling.y, rotation );
            UVTransform transform{};
            CHECK( UVTransformFromAssimp( translation, scaling, rotation, TextureWrap::REPEAT, TextureWrap::REPEAT, transform ) == exact );
            CHECK( transform._space == UVTransformSpace::AssimpBake );
            for ( const float2& uv : uvs )
            {
                // Cases without whole-unit wrap folding keep the raw translation
                const float2 expected = bake( translation, scaling, rotation, uv );
                const float2 result = ApplyAffine( ToAffine( transform ), uv );
                CHECK( result.x == Catch::Approx( expected.x ).margin( 1e-5 ) );
                CHECK( result.y == Catch::Approx( expected.y ).margin( 1e-5 ) );
            }
        }

        SECTION( "Non-uniform scale with rotation matches Assimp's S*R bake, not glTF R*S" )
        {
            UVTransform transform{};
            REQUIRE_FALSE( UVTransformFromAssimp( float2{ 0.f, 0.f }, float2{ 2.f, 1.f }, to_F32( M_PI_DIV_2 ), TextureWrap::REPEAT, TextureWrap::REPEAT, transform ) );
            const float2 result = ApplyAffine( ToAffine( transform ), float2{ 0.25f, 0.75f } );
            CHECK( result.x == Catch::Approx( 0.f ).margin( 1e-5 ) );
            CHECK( result.y == Catch::Approx( 0.25f ).margin( 1e-5 ) );
        }

        SECTION( "A rotation below Assimp's threshold is dropped but still keeps the translation unfolded" )
        {
            UVTransform transform{};
            const F32 quarterDegree = to_F32( 0.25 * M_PI / 180.0 );
            REQUIRE( UVTransformFromAssimp( float2{ -1.f, 0.f }, float2{ 1.f, 1.f }, quarterDegree, TextureWrap::CLAMP_TO_EDGE, TextureWrap::CLAMP_TO_EDGE, transform ) );
            CHECK( transform._rotation == 0.f );
            CHECK( transform._offset.x == -1.f );
        }

        SECTION( "Repeat-wrapped whole-unit translations fold when rotation is zero" )
        {
            UVTransform transform{};
            REQUIRE( UVTransformFromAssimp( float2{ 1.f, 0.f }, float2{ 0.5f, 1.f }, 0.f, TextureWrap::REPEAT, TextureWrap::REPEAT, transform ) );
            CHECK( transform._offset.x == Catch::Approx( 0.f ).margin( 1e-6 ) );
            const float2 result = ApplyAffine( ToAffine( transform ), float2{ 0.25f, 0.f } );
            CHECK( result.x == Catch::Approx( 0.375f ).margin( 1e-5 ) );
        }

        SECTION( "Mirror-wrapped whole-unit translations fold like Assimp when rotation is zero" )
        {
            const std::pair<F32, F32> offsets[]
            {
                { 1.f, 1.f },     // Assimp leaves +1 alone
                { -1.f, 1.f },    // but folds -1 to +1
                { 3.f, 1.f },
                { -2.f, 0.f }
            };
            for ( const auto& [offset, folded] : offsets )
            {
                CAPTURE( offset );
                UVTransform transform{};
                REQUIRE( UVTransformFromAssimp( float2{ offset, 0.f }, float2{ 0.25f, 1.f }, 0.f, TextureWrap::MIRROR_REPEAT, TextureWrap::MIRROR_REPEAT, transform ) );
                CHECK( transform._offset.x == Catch::Approx( folded ).margin( 1e-6 ) );
            }

            UVTransform transform{};
            REQUIRE( UVTransformFromAssimp( float2{ -1.f, 0.f }, float2{ 0.25f, 1.f }, 0.f, TextureWrap::MIRROR_REPEAT, TextureWrap::MIRROR_REPEAT, transform ) );
            const float2 result = ApplyAffine( ToAffine( transform ), float2{ 0.5f, 0.f } );
            CHECK( result.x == Catch::Approx( 0.75f ).margin( 1e-5 ) );
        }
    }

    TEST_CASE( "A texture's UV set and transform survive the geometry cache unchanged", "[mesh_import][materials][uv_transform][cooked_assets]" )
    {
        Import::MaterialData saved;
        Import::TextureEntry& emissive = saved._textures[to_base( TextureSlot::EMISSIVE )];
        emissive.textureName( "emissive.png" );
        emissive.uvSet( 1u );
        emissive.uvTransform( UVTransform{ ._offset = { -0.8635584f, 1.12502563f }, ._scale = { 30.f, -30.f }, ._rotation = 0.08726647f, ._space = UVTransformSpace::AssimpBake } );

        ByteBuffer buffer;
        REQUIRE( saved.serialize( buffer ) );

        Import::MaterialData loaded;
        REQUIRE( loaded.deserialize( buffer ) );
        const Import::TextureEntry& loadedEmissive = loaded._textures[to_base( TextureSlot::EMISSIVE )];
        CHECK( loadedEmissive.uvSet() == 1u );
        CHECK( loadedEmissive.uvTransform() == emissive.uvTransform() );
        CHECK( loadedEmissive.uvTransform()._space == UVTransformSpace::AssimpBake );
        CHECK( Import::SamplesUVSet( loaded, 1u ) );
        CHECK( Import::SamplesUVSet( loaded, 0u ) == false );
        CHECK( loaded._textures[to_base( TextureSlot::UNIT0 )].uvTransform().isIdentity() );
    }

    TEST_CASE( "The second UV set packs after the colours and leaves neighbouring attributes intact", "[mesh_import][uv_transform]" )
    {
        using Colour = VertexBuffer::Colour;
        using Vertex = VertexBuffer::Vertex;

        AttributeFlags used{};
        for ( const AttribLocation location : { AttribLocation::POSITION, AttribLocation::TEXCOORD, AttribLocation::NORMAL, AttribLocation::TANGENT,
                                                AttribLocation::COLOR, AttribLocation::TEXCOORD1, AttribLocation::BONE_WEIGHT, AttribLocation::BONE_INDICE } )
        {
            used[to_base( location )] = true;
        }

        Vertex vertex{};
        vertex._position = { 1.f, 2.f, 3.f };
        vertex._texcoord = { 0.25f, 0.75f };
        vertex._normal = 0.5f;
        vertex._tangent = -0.25f;
        vertex._weights = { 255u, 0u, 0u, 0u };
        vertex._indices = { 3u, 5u, 7u, 9u };
        const vector<Vertex> vertices( 2u, vertex );
        const vector<Colour> colours{ Colour{ 1u, 2u, 3u, 4u }, Colour{ U16_MAX } };
        const vector<float2> texCoords1{ float2{ -3.5f, 12.125f }, float2{ 0.5f, 1e-7f } };

        const AttributeMap map = VertexBuffer::GenerateAttributeMap( used );
        const size_t stride = map._vertexBindings[0]._strideInBytes;
        const AttributeDescriptor& uv1Desc = map._attributes[to_base( AttribLocation::TEXCOORD1 )];
        CHECK( uv1Desc._dataType == GFXDataFormat::FLOAT_32 );
        CHECK_FALSE( uv1Desc._normalized );
        CHECK( uv1Desc._componentsPerElement == 2u );

        vector<Byte> bytes( stride * vertices.size() );
        REQUIRE( VertexBuffer::PackVertices( vertices, colours, texCoords1, used, bytes.data(), bytes.size() ) );

        const auto readAt = [&bytes]<typename T>( const size_t offset, T& out )
        {
            REQUIRE( offset + sizeof( T ) <= bytes.size() );
            std::memcpy( &out, bytes.data() + offset, sizeof( T ) );
        };
        const auto offsetOf = [&map]( const AttribLocation location )
        {
            return map._attributes[to_base( location )]._strideInBytes;
        };

        for ( size_t i = 0u; i < vertices.size(); ++i )
        {
            CAPTURE( i );
            const size_t base = stride * i;

            float3 positionOut{};
            readAt( base + offsetOf( AttribLocation::POSITION ), positionOut );
            CHECK( positionOut == vertex._position );

            float2 uv0Out{};
            readAt( base + offsetOf( AttribLocation::TEXCOORD ), uv0Out );
            CHECK( uv0Out == vertex._texcoord );

            Colour colourOut{};
            readAt( base + offsetOf( AttribLocation::COLOR ), colourOut );
            CHECK( colourOut == colours[i] );

            float2 uv1Out{};
            readAt( base + offsetOf( AttribLocation::TEXCOORD1 ), uv1Out );
            CHECK( std::memcmp( &uv1Out, &texCoords1[i], sizeof( float2 ) ) == 0 );

            vec4<U8> weightsOut{};
            readAt( base + offsetOf( AttribLocation::BONE_WEIGHT ), weightsOut );
            CHECK( weightsOut == vertex._weights );

            vec4<U8> indicesOut{};
            readAt( base + offsetOf( AttribLocation::BONE_INDICE ), indicesOut );
            CHECK( indicesOut == vertex._indices );
        }

        SECTION( "A buffer without the second UV set pays nothing for it" )
        {
            used[to_base( AttribLocation::TEXCOORD1 )] = false;
            const AttributeMap without = VertexBuffer::GenerateAttributeMap( used );
            CHECK( without._vertexBindings[0]._strideInBytes + sizeof( float2 ) == stride );
            CHECK( without._attributes[to_base( AttribLocation::TEXCOORD1 )]._dataType == GFXDataFormat::COUNT );
        }

        SECTION( "A restored UV1 stream packs after it was emptied" )
        {
            // resizeVertexCount grows from the TEXCOORD1 attribute flag, so a stream cleared by setVertexCount(0)
            // is sized again on the next growth and PackVertices keeps its size assertion
            vector<float2> restored( vertices.size(), float2{ 0.f, 0.f } );
            REQUIRE( VertexBuffer::PackVertices( vertices, colours, restored, used, bytes.data(), bytes.size() ) );
        }
    }

    TEST_CASE( "A material extension block lists only the transformed slots after its header", "[materials][uv_transform]" )
    {
        using namespace MaterialExtensions;

        std::array<UVTransform, 6> transforms{};
        std::array<bool, 6> hasTexture{ true, true, true, false, true, true };
        vector<float4> block;

        SECTION( "Identity transforms and missing textures need no block" )
        {
            transforms[3]._offset = { 0.5f, 0.f }; // no texture in slot 3
            BuildBlock( transforms, hasTexture, DielectricSpecular{}, 0.f, block );
            CHECK( block.empty() );
        }

        SECTION( "Transformed slots follow the header in slot order" )
        {
            transforms[1] = UVTransform{ ._offset = { 0.5f, 0.f }, ._scale = { 2.f, 1.f }, ._rotation = 0.25f };
            transforms[4] = UVTransform{ ._scale = { 30.f, -30.f } };
            BuildBlock( transforms, hasTexture, DielectricSpecular{}, 0.f, block );

            REQUIRE( block.size() == HEADER_SIZE + 2u * TRANSFORM_STRIDE );
            CHECK( std::bit_cast<U32>( block[0].x ) == to_base( Feature::TEXTURE_TRANSFORMS ) );
            CHECK( std::bit_cast<U32>( block[0].y ) == ((1u << 1u) | (1u << 4u)) );
            CHECK( block[0].z == 0.f );
            CHECK( block[0].w == 0.f );

            const UVAffine first = ToAffine( transforms[1] );
            CHECK( block[1] == float4{ first._row0, 0.f } );
            CHECK( block[2] == float4{ first._row1, 0.f } );
            const UVAffine second = ToAffine( transforms[4] );
            CHECK( block[3] == float4{ second._row0, 0.f } );
            CHECK( block[4] == float4{ second._row1, 0.f } );
        }

        const DielectricSpecular specular{ ._colour = { 0.5f, 2.f, 1.f }, ._factor = 0.25f, ._ior = 1.5f };
        const F32 reflectance = IORReflectance( specular._ior );
        const float4 expectedSpecular{ reflectance * 0.5f, reflectance * 2.f, reflectance, 0.25f };

        SECTION( "Dielectric specular terms alone make a block with an empty transform mask" )
        {
            BuildBlock( transforms, hasTexture, specular, 0.f, block );

            REQUIRE( block.size() == HEADER_SIZE + DIELECTRIC_SPECULAR_STRIDE );
            CHECK( std::bit_cast<U32>( block[0].x ) == to_base( Feature::DIELECTRIC_SPECULAR ) );
            CHECK( std::bit_cast<U32>( block[0].y ) == 0u );
            CHECK( block[1] == expectedSpecular );
        }

        SECTION( "Dielectric specular terms follow the transforms" )
        {
            transforms[2] = UVTransform{ ._offset = { 0.f, 0.5f } };
            transforms[5] = UVTransform{ ._rotation = 1.f };
            BuildBlock( transforms, hasTexture, specular, 0.f, block );

            const U32 transformMask = (1u << 2u) | (1u << 5u);
            REQUIRE( block.size() == HEADER_SIZE + 2u * TRANSFORM_STRIDE + DIELECTRIC_SPECULAR_STRIDE );
            CHECK( std::bit_cast<U32>( block[0].x ) == (to_base( Feature::TEXTURE_TRANSFORMS ) | to_base( Feature::DIELECTRIC_SPECULAR )) );
            CHECK( std::bit_cast<U32>( block[0].y ) == transformMask );
            // Where the shader looks for the section
            const size_t specularIndex = 1u + 2u * to_size( std::popcount( transformMask ) );
            CHECK( specularIndex == block.size() - 1u );
            CHECK( block[specularIndex] == expectedSpecular );
        }

        SECTION( "Authored values are stored without clamping" )
        {
            const DielectricSpecular unclamped{ ._colour = { 40.f, 0.f, 3.f }, ._factor = 0.f, ._ior = 0.f };
            BuildBlock( transforms, hasTexture, unclamped, 0.f, block );

            REQUIRE( block.size() == HEADER_SIZE + DIELECTRIC_SPECULAR_STRIDE );
            // An IOR of 0 reflects everything (KHR_materials_ior keeps it for backward compatibility)
            CHECK( IORReflectance( 0.f ) == 1.f );
            CHECK( block[1] == float4{ 40.f, 0.f, 3.f, 0.f } );
        }

        SECTION( "Transmission alone needs a block with only its section" )
        {
            BuildBlock( transforms, hasTexture, DielectricSpecular{}, 0.75f, block );

            REQUIRE( block.size() == HEADER_SIZE + TRANSMISSION_STRIDE );
            CHECK( std::bit_cast<U32>( block[0].x ) == to_base( Feature::TRANSMISSION ) );
            CHECK( std::bit_cast<U32>( block[0].y ) == 0u );
            CHECK( block[1] == float4{ 0.75f, 0.f, 0.f, 0.f } );
        }

        SECTION( "Transmission follows transforms and dielectric specular" )
        {
            transforms[2] = UVTransform{ ._offset = { 0.f, 0.25f } };
            BuildBlock( transforms, hasTexture, specular, 1.f, block );

            REQUIRE( block.size() == HEADER_SIZE + TRANSFORM_STRIDE + DIELECTRIC_SPECULAR_STRIDE + TRANSMISSION_STRIDE );
            CHECK( std::bit_cast<U32>( block[0].x ) == (to_base( Feature::TEXTURE_TRANSFORMS ) | to_base( Feature::DIELECTRIC_SPECULAR ) | to_base( Feature::TRANSMISSION )) );
            CHECK( std::bit_cast<U32>( block[0].y ) == 1u << 2u );
            CHECK( block[3] == expectedSpecular );
            CHECK( block[4] == float4{ 1.f, 0.f, 0.f, 0.f } );
        }
    }

    TEST_CASE( "The material extension pool shares identical blocks and reuses released space", "[materials][uv_transform]" )
    {
        MaterialExtensionPool pool;
        vector<float4> mirror;
        U32 first = 0u, last = 0u;

        // Offset 0 is the reserved empty block
        REQUIRE( pool.sync( mirror, first, last ) );
        CHECK( pool.size() == 1u );
        CHECK( mirror.size() == 1u );
        CHECK( mirror[0] == float4{ 0.f, 0.f, 0.f, 0.f } );
        CHECK_FALSE( pool.sync( mirror, first, last ) );

        const vector<float4> blockA{ float4{ 1.f, 2.f, 3.f, 4.f }, float4{ 5.f, 6.f, 7.f, 8.f } };
        const vector<float4> blockB{ float4{ 9.f, 9.f, 9.f, 9.f }, float4{ 1.f, 1.f, 1.f, 1.f }, float4{ 2.f, 2.f, 2.f, 2.f } };
        const vector<float4> blockC{ float4{ -1.f, -2.f, -3.f, -4.f } };

        const U32 a = pool.acquire( blockA );
        const U32 b = pool.acquire( blockB );
        CHECK( a == 1u );
        CHECK( b == 3u );
        CHECK( pool.acquire( blockA ) == a );
        CHECK( pool.blockCount() == 2u );

        REQUIRE( pool.sync( mirror, first, last ) );
        CHECK( first == 1u );
        CHECK( last == 5u );
        REQUIRE( mirror.size() == 6u );
        CHECK( mirror[1] == blockA[0] );
        CHECK( mirror[5] == blockB[2] );

        // Still referenced once: the block stays
        pool.release( a );
        CHECK( pool.blockCount() == 2u );
        pool.release( a );
        CHECK( pool.blockCount() == 1u );

        // A smaller block fits the released space
        const U32 c = pool.acquire( blockC );
        CHECK( c == a );
        REQUIRE( pool.sync( mirror, first, last ) );
        CHECK( first == c );
        CHECK( last == c );
        CHECK( mirror[c] == blockC[0] );

        // Releasing the tail shrinks the pool
        pool.release( b );
        CHECK( pool.size() == 2u );
        pool.release( c );
        CHECK( pool.size() == 1u );
        CHECK( pool.blockCount() == 0u );
    }

    TEST_CASE( "Flat geometry cache names keep nested paths and underscores distinct", "[mesh_import]" )
    {
        const ResourcePath modelPath{ "Assets/Models" };
        Import::ImportData nested{ modelPath, "folder/mesh.gltf" };
        Import::ImportData underscored{ modelPath, "folder_mesh.gltf" };
        Import::ImportData nestedBackslash{ modelPath, "folder\\mesh.gltf" };
        Import::ImportData longUnderscores{ modelPath, string( 125u, '_' ) + ".fbx" };

        const string nestedFlat = Import::FlatGeometryCacheFileName( nested );
        const string underscoredFlat = Import::FlatGeometryCacheFileName( underscored );
        const string backslashFlat = Import::FlatGeometryCacheFileName( nestedBackslash );
        const string longFlat = Import::FlatGeometryCacheFileName( longUnderscores );

        CHECK( nestedFlat.size() == 16u );
        CHECK( underscoredFlat.size() == 16u );
        CHECK( longFlat.size() == 16u );
        CHECK( nestedFlat != underscoredFlat );
        CHECK( nestedFlat != backslashFlat );
        CHECK( Util::StringFormat( "{}.DVDAnim", longFlat ).size() < 255u );

        nested._cacheName = "folder/mesh.gltf.normalized-v2-00000000-00000000-00000000-00000000";
        underscored._cacheName = "folder_mesh.gltf.normalized-v2-00000000-00000000-00000000-00000000";
        CHECK( Import::FlatGeometryCacheFileName( nested ) != Import::FlatGeometryCacheFileName( underscored ) );
    }

    TEST_CASE( "Geometry cache warm loads refuse a mismatched stored identity in either order", "[mesh_import]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath cacheDir = getTemporaryDirectory() /
                                      Util::StringFormat( "divide-mesh-cache-identity-{}", suffix );
        REQUIRE( createDirectory( cacheDir ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( cacheDir );
            DIVIDE_UNUSED( removeError );
        };

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };

        const ResourcePath nestedPath{ "Assets/Models" };
        const ResourcePath wrongPath{ "assets/other" };
        const Str<256> nestedName{ "folder/mesh.gltf" };
        const Str<256> underscoredName{ "folder_mesh.gltf" };
        Import::ImportData nestedIdentity{ nestedPath, nestedName };
        Import::ImportData underscoredIdentity{ nestedPath, underscoredName };
        const string nestedFlat = Import::FlatGeometryCacheFileName( nestedIdentity );
        const string underscoredFlat = Import::FlatGeometryCacheFileName( underscoredIdentity );
        REQUIRE( nestedFlat != underscoredFlat );

        const auto writeIdentityCache = [&]( const std::string_view fileStem,
                                             const Str<256>& storedName,
                                             const ResourcePath& storedPath )
        {
            ByteBuffer buffer;
            buffer << Import::GeometryCacheByteBufferVersion();
            buffer << _ID( "BufferEntryPoint" );
            buffer << storedName;
            buffer << storedPath;
            buffer << true;
            buffer << size_t{ 0u };
            REQUIRE( buffer.dumpToFile( cacheDir, Util::StringFormat( "{}.DVDGeom", fileStem ) ) );
        };

        writeIdentityCache( nestedFlat, nestedName, nestedPath );
        writeIdentityCache( underscoredFlat, underscoredName, nestedPath );

        const auto assertRejected = [&]( const Str<256>& requestedName,
                                         const ResourcePath& requestedPath,
                                         const std::string_view fileStem )
        {
            Import::ImportData requested{ requestedPath, requestedName };
            CHECK_FALSE( requested.loadFromFile( context, cacheDir, fileStem ) );
            CHECK( requested.modelName() == requestedName );
            CHECK( requested.modelPath() == requestedPath );
            CHECK_FALSE( requested.loadedFromFile() );
            CHECK( requested._vertexBuffer == nullptr );
        };

        // Two-way name mismatch against the other source's cache in the same directory.
        assertRejected( underscoredName, nestedPath, nestedFlat );
        assertRejected( nestedName, nestedPath, underscoredFlat );

        // Path mismatch against the nested cache that otherwise matches the name.
        assertRejected( nestedName, wrongPath, nestedFlat );

        // A fixture written with a stale version must miss even when the identity matches, so a bump
        // cannot leave this test green against an unread production version constant.
        ByteBuffer staleVersion;
        staleVersion << U16{ to_U16( Import::GeometryCacheByteBufferVersion() + 1u ) };
        staleVersion << _ID( "BufferEntryPoint" );
        staleVersion << nestedName;
        staleVersion << nestedPath;
        staleVersion << true;
        staleVersion << size_t{ 0u };
        const string staleStem = "folder_-mesh.stale.gltf";
        REQUIRE( staleVersion.dumpToFile( cacheDir, Util::StringFormat( "{}.DVDGeom", staleStem ) ) );
        assertRejected( nestedName, nestedPath, staleStem );
    }

    TEST_CASE( "Animation caches refuse mismatched identity and legacy files without DVDAnimId", "[mesh_import]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath cacheDir = getTemporaryDirectory() /
                                      Util::StringFormat( "divide-mesh-anim-cache-{}", suffix );
        REQUIRE( createDirectory( cacheDir ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( cacheDir );
            DIVIDE_UNUSED( removeError );
        };

        const ResourcePath modelPath{ "Assets/Models" };
        const Str<256> modelName{ "animated.fbx" };
        Import::ImportData identity{ modelPath, modelName };
        const string stem = Import::FlatGeometryCacheFileName( identity );
        const string animFile = Util::StringFormat( "{}.DVDAnim", stem );

        CHECK_FALSE( Import::AnimationCacheMatches( identity, cacheDir ) );

        ByteBuffer legacyPayload;
        legacyPayload << U32{ 1u };
        REQUIRE( legacyPayload.dumpToFile( cacheDir, animFile ) );
        // Short legacy payloads must miss cleanly (no ByteBuffer bounds abort on a U64 signature read).
        CHECK_FALSE( Import::AnimationCacheMatches( identity, cacheDir ) );

        ByteBuffer tooShortForSignature;
        tooShortForSignature << U8{ 0u };
        REQUIRE( tooShortForSignature.dumpToFile( cacheDir, animFile ) );
        CHECK_FALSE( Import::AnimationCacheMatches( identity, cacheDir ) );

        ByteBuffer wrongModel;
        wrongModel << _ID( "DVDAnimId" );
        wrongModel << Import::GeometryCacheByteBufferVersion();
        wrongModel << Str<256>{ "other.fbx" };
        wrongModel << modelPath;
        wrongModel << identity._sourceHash;
        REQUIRE( wrongModel.dumpToFile( cacheDir, animFile ) );
        CHECK_FALSE( Import::AnimationCacheMatches( identity, cacheDir ) );

        // An import whose sources could not be hashed never matches, even a file recorded with the same zero hash
        ByteBuffer zeroHash;
        zeroHash << _ID( "DVDAnimId" );
        zeroHash << Import::GeometryCacheByteBufferVersion();
        zeroHash << modelName;
        zeroHash << modelPath;
        zeroHash << U64{ 0u };
        REQUIRE( zeroHash.dumpToFile( cacheDir, animFile ) );
        REQUIRE( identity._sourceHash == 0u );
        CHECK_FALSE( Import::AnimationCacheMatches( identity, cacheDir ) );

        identity._sourceHash = 0x5eedu;
        ByteBuffer matching;
        matching << _ID( "DVDAnimId" );
        matching << Import::GeometryCacheByteBufferVersion();
        matching << modelName;
        matching << modelPath;
        matching << identity._sourceHash;
        REQUIRE( matching.dumpToFile( cacheDir, animFile ) );
        CHECK( Import::AnimationCacheMatches( identity, cacheDir ) );
    }
}
