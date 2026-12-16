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
#include "Geometry/Importer/Headers/DVDConverter.h"
#include "Geometry/Importer/Headers/MeshImporter.h"
#include "Geometry/Material/Headers/LegacyMaterialConversion.h"
#include "UnitTests/Test-Engine/ConsoleScope.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/Object3DTriangleList.h"
#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"

#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/texture.h>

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
        CHECK( splitPathToNameAndLocation( first )._fileName.length() == std::string_view{ "Model.glb-" }.size() + 16u );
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

    TEST_CASE( "Padded imported meshes share one vertex layout whatever attributes they lack", "[mesh_import][vertex_layout]" )
    {
        const auto flags = []( std::initializer_list<AttribLocation> locations )
        {
            AttributeFlags ret{};
            for ( const AttribLocation location : locations )
            {
                ret[to_base( location )] = true;
            }
            return ret;
        };

        const AttributeFlags full = flags( { AttribLocation::POSITION, AttribLocation::TEXCOORD, AttribLocation::NORMAL,
                                             AttribLocation::TANGENT } );
        const AttributeMap reference = VertexBuffer::GenerateAttributeMap( full, true );
        REQUIRE( reference._vertexBindings.size() == 1u );

        // A complete mesh has the same layout padded or not, so it shares programs with procedural geometry
        CHECK( reference == VertexBuffer::GenerateAttributeMap( full, false ) );
        CHECK( reference._vertexBindings[0]._strideInBytes == 28u );

        for ( const AttributeFlags& partial : { flags( { AttribLocation::POSITION } ),
                                                flags( { AttribLocation::POSITION, AttribLocation::TEXCOORD } ),
                                                flags( { AttribLocation::POSITION, AttribLocation::NORMAL } ) } )
        {
            CHECK( VertexBuffer::GenerateAttributeMap( partial, true ) == reference );
            CHECK( VertexBuffer::VertexSize( partial, true ) == 28u );
        }

        // Colour is never padded, but a mesh that has one keeps it
        const AttributeFlags coloured = flags( { AttribLocation::POSITION, AttribLocation::COLOR } );
        CHECK( VertexBuffer::GenerateAttributeMap( coloured, true ) != reference );
        CHECK( VertexBuffer::VertexSize( coloured, true ) == 32u );

        // Without padding, the layout follows the attributes
        CHECK( VertexBuffer::GenerateAttributeMap( flags( { AttribLocation::POSITION } ), false ) != reference );
        CHECK( VertexBuffer::VertexSize( flags( { AttribLocation::POSITION } ), false ) == sizeof( float3 ) );

        // Skinned meshes share their own layout: the rigid one followed by the bone weights and indices
        const AttributeFlags skinned = flags( { AttribLocation::POSITION, AttribLocation::BONE_WEIGHT, AttribLocation::BONE_INDICE } );
        const AttributeFlags skinnedFull = flags( { AttribLocation::POSITION, AttribLocation::TEXCOORD, AttribLocation::NORMAL,
                                                    AttribLocation::TANGENT, AttribLocation::BONE_WEIGHT, AttribLocation::BONE_INDICE } );
        const AttributeMap skinnedMap = VertexBuffer::GenerateAttributeMap( skinned, true );
        CHECK( skinnedMap == VertexBuffer::GenerateAttributeMap( skinnedFull, true ) );
        CHECK( skinnedMap._vertexBindings[0]._strideInBytes == 36u );
        CHECK( skinnedMap._attributes[to_base( AttribLocation::BONE_WEIGHT )]._strideInBytes == 28u );
        CHECK( skinnedMap._attributes[to_base( AttribLocation::BONE_INDICE )]._strideInBytes == 32u );
    }

    TEST_CASE( "Padded vertices mark missing normals and tangents and zero missing texture coordinates", "[mesh_import][vertex_layout]" )
    {
        VertexBuffer::Vertex vertex{};
        vertex._position = { 1.f, 2.f, 3.f };
        vertex._texcoord = { 0.25f, 0.75f };
        vertex._normal = 0.5f;
        vertex._tangent = -0.25f;
        vertex._colour = { 10u, 20u, 30u, 40u };
        vertex._weights = { 255u, 0u, 0u, 0u };
        vertex._indices = { 3u, 0u, 0u, 0u };
        const vector<VertexBuffer::Vertex> vertices{ vertex };

        AttributeFlags positionOnly{};
        positionOnly[to_base( AttribLocation::POSITION )] = true;

        std::array<Byte, 40u> packed{};
        REQUIRE( VertexBuffer::PackVertices( vertices, positionOnly, true, packed.data(), 28u ) );
        const AttributeMap layout = VertexBuffer::GenerateAttributeMap( positionOnly, true );
        const auto read = [&]( const AttribLocation location, auto& value )
        {
            std::memcpy( &value, packed.data() + layout._attributes[to_base( location )]._strideInBytes, sizeof value );
        };

        float3 position; read( AttribLocation::POSITION, position );
        float2 texCoord; read( AttribLocation::TEXCOORD, texCoord );
        F32 normal = 0.f; read( AttribLocation::NORMAL, normal );
        F32 tangent = 0.f; read( AttribLocation::TANGENT, tangent );
        CHECK( position == vertex._position );
        CHECK( texCoord == float2{ 0.f, 0.f } );
        CHECK( normal == VertexBuffer::PADDED_MISSING_DIRECTION );
        CHECK( tangent == VertexBuffer::PADDED_MISSING_DIRECTION );
        CHECK( layout._attributes[to_base( AttribLocation::COLOR )]._dataType == GFXDataFormat::COUNT );

        // Present attributes keep their values, bones included
        AttributeFlags skinned = positionOnly;
        skinned[to_base( AttribLocation::NORMAL )] = true;
        skinned[to_base( AttribLocation::BONE_WEIGHT )] = true;
        skinned[to_base( AttribLocation::BONE_INDICE )] = true;
        CHECK_FALSE( VertexBuffer::PackVertices( vertices, skinned, true, packed.data(), 28u ) );
        REQUIRE( VertexBuffer::PackVertices( vertices, skinned, true, packed.data(), packed.size() ) );
        const AttributeMap skinnedLayout = VertexBuffer::GenerateAttributeMap( skinned, true );
        const auto readSkinned = [&]( const AttribLocation location, auto& value )
        {
            std::memcpy( &value, packed.data() + skinnedLayout._attributes[to_base( location )]._strideInBytes, sizeof value );
        };
        readSkinned( AttribLocation::NORMAL, normal );
        readSkinned( AttribLocation::TANGENT, tangent );
        vec4<U8> weights; readSkinned( AttribLocation::BONE_WEIGHT, weights );
        vec4<U8> indices; readSkinned( AttribLocation::BONE_INDICE, indices );
        CHECK( normal == vertex._normal );
        CHECK( tangent == VertexBuffer::PADDED_MISSING_DIRECTION );
        CHECK( weights == vertex._weights );
        CHECK( indices == vertex._indices );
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

    TEST_CASE( "Flat geometry cache names keep nested paths and underscores distinct", "[mesh_import]" )
    {
        const ResourcePath modelPath{ "assets/models" };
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

        const ResourcePath nestedPath{ "assets/models" };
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

        const ResourcePath modelPath{ "assets/models" };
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
