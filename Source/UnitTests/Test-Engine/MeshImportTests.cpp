// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Animations/Headers/AnimationUtils.h"
#include "Geometry/Animations/Headers/Bone.h"
#include "Geometry/Importer/Headers/DVDConverter.h"
#include "Geometry/Importer/Headers/MeshImporter.h"
#include "Geometry/Material/Headers/LegacyMaterialConversion.h"
#include "UnitTests/Test-Engine/ConsoleScope.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/Object3DTriangleList.h"
#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/File/Headers/FileManagement.h"

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

namespace Divide
{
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
            DVDConverter::detail::LoadSubMeshMaterial( material, &scene, ResourcePath{}, 0u, Str<128>{ "synthetic" }, format, true );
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
        REQUIRE( wrongModel.dumpToFile( cacheDir, animFile ) );
        CHECK_FALSE( Import::AnimationCacheMatches( identity, cacheDir ) );

        ByteBuffer matching;
        matching << _ID( "DVDAnimId" );
        matching << Import::GeometryCacheByteBufferVersion();
        matching << modelName;
        matching << modelPath;
        REQUIRE( matching.dumpToFile( cacheDir, animFile ) );
        CHECK( Import::AnimationCacheMatches( identity, cacheDir ) );
    }
}
