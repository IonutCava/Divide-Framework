// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Utility/Headers/XMLNode.h"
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
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"

#include <assimp/GltfMaterial.h>
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/texture.h>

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

    TEST_CASE( "Legacy OBJ and Collada materials convert to metallic-roughness at import", "[mesh_import][materials]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ConsoleScope console{};

        // Assertions only log in tests, so a failed one shows up as an error entry
        string errors;
        size_t callbackID = Console::BindConsoleOutput( [&errors]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                errors.append( entry._text );
                errors.append( "\n" );
            }
        } );
        SCOPE_EXIT
        {
            auto unbound = Console::UnbindConsoleOutput( callbackID );
            DIVIDE_UNUSED( unbound );
        };

        // The TestLegacyMaterials content (Tools/GenerateLegacyMaterialScene.py). Material names end in _Ns<exponent>.
        for ( const auto& [fileName, format, expectedMaterials] : { std::tuple{ "LegacySpheres.obj", GeometryFormat::OBJ, 13u },
                                                                    std::tuple{ "LegacySpheres.dae", GeometryFormat::DAE, 7u } } )
        {
            CAPTURE( fileName );
            Assimp::Importer importer;
            const ResourcePath path = ResourcePath{ "assets" } / "models" / "legacymaterials" / fileName;
            const aiScene* scene = importer.ReadFile( path.string().c_str(), DVDConverter::ConfigureImporter( importer ) );
            REQUIRE( scene != nullptr );

            U32 converted = 0u;
            for ( U32 i = 0u; i < scene->mNumMaterials; ++i )
            {
                Import::MaterialData material;
                DVDConverter::detail::TextureSearch search{ ._textureFolderName = ResourcePath{ "legacymaterials" } };
                DVDConverter::detail::LoadSubMeshMaterial( material, scene, search, to_U16( i ), Str<128>{ "legacy" }, format, true );
                const string name{ material.name().c_str() };
                const size_t exponentStart = name.rfind( "_Ns" );
                if ( exponentStart == string::npos )
                {
                    // Assimp's OBJ default material
                    continue;
                }

                CAPTURE( name.c_str() );
                const F32 exponent = std::stof( name.substr( exponentStart + 3 ).c_str() );
                // _Black_ spheres have specular 0 and _Dim_ spheres 0.25. The _Ks_ sphere is white with a specular map of
                // half-white stripes, which scales its intensity to 0.5. The rest are white.
                F32 specular = 1.f;
                if ( name.find( "_Black_" ) != string::npos )
                {
                    specular = 0.f;
                }
                else if ( name.find( "_Dim_" ) != string::npos )
                {
                    specular = 0.25f;
                }
                else if ( name.find( "_Ks_" ) != string::npos )
                {
                    specular = 0.5f;
                }
                const F32 peakMatchedExponent = std::max( specular * (exponent + 8.f) - 8.f, 0.f );
                CHECK( material.shadingMode() == ShadingMode::PBR_MR );
                CHECK( material.metallic() == Catch::Approx( 0.f ) );
                CHECK( material.roughness() == Catch::Approx( LegacyMaterial::BlinnPhongExponentToRoughness( peakMatchedExponent ) ) );
                // Conversion folds a specular map into roughness and never binds it.
                CHECK( material._textures[to_base( TextureSlot::SPECULAR )].textureName().empty() );
                if ( name.find( "Checker" ) != string::npos )
                {
                    CHECK_FALSE( material._textures[to_base( TextureSlot::UNIT0 )].textureName().empty() );
                }
                ++converted;
            }
            CHECK( converted == expectedMaterials );
        }

        Console::Flush();
        INFO( errors.c_str() );
        CHECK( errors.empty() );
    }

    TEST_CASE( "The same legacy rifle converts to the same roughness from OBJ and ASE", "[mesh_import][materials]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ConsoleScope console{};

        // rifle.mtl has Ks 0.898 and Ns 128; Rifle2.ase stores the same values, but Assimp multiplies *MATERIAL_SHINE by 15.
        const auto firstMaterialRoughness = []( const char* fileName, const GeometryFormat format )
        {
            CAPTURE( fileName );
            Assimp::Importer importer;
            const ResourcePath path = ResourcePath{ "assets" } / "models" / fileName;
            const aiScene* scene = importer.ReadFile( path.string().c_str(), DVDConverter::ConfigureImporter( importer ) );
            REQUIRE( scene != nullptr );
            for ( U32 i = 0u; i < scene->mNumMaterials; ++i )
            {
                Import::MaterialData material;
                DVDConverter::detail::TextureSearch search{};
                DVDConverter::detail::LoadSubMeshMaterial( material, scene, search, to_U16( i ), Str<128>{ "rifle" }, format, true );
                if ( material.specular().r > 0.8f )
                {
                    CHECK( material.shadingMode() == ShadingMode::PBR_MR );
                    return material.roughness();
                }
            }
            FAIL( "no material with the rifle's 0.898 specular" );
            return 0.f;
        };

        const F32 expected = LegacyMaterial::BlinnPhongExponentToRoughness( 0.898039f * (128.f + 8.f) - 8.f );
        CHECK( firstMaterialRoughness( "rifle.obj", GeometryFormat::OBJ ) == Catch::Approx( expected ).margin( 1e-4f ) );
        CHECK( firstMaterialRoughness( "Rifle2.ase", GeometryFormat::ASE ) == Catch::Approx( expected ).margin( 1e-4f ) );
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

    TEST_CASE( "Character import normalization grounds bind and animated poses at the intended sizes", "[mesh_import][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        for ( const auto& [name, minHeight, maxHeight] : {
            std::tuple{"dwarf.x", 1.7f, 1.9f},
            std::tuple{"Bob.md5mesh", 2.5f, 2.9f},
            std::tuple{"Testwuson.x", 0.8f, 1.2f} } )
        {
            CAPTURE( name );
            XML::detail::SerializerContext settings;
            const string settingsName = Util::StringFormat( "{}.import.xml", name );
            REQUIRE( settings.read( ResourcePath{"assets"} / "models", settingsName.c_str(), "import" ) );
            const XML::Node rotation = settings.rootNode().child( "rotation" );
            REQUIRE( rotation.tryAttribute<F32>( "x" ).has_value() );
            REQUIRE( rotation.tryAttribute<F32>( "y" ).has_value() );
            REQUIRE( rotation.tryAttribute<F32>( "z" ).has_value() );
            REQUIRE( settings.rootNode().child( "scale" ).tryValue<F32>().has_value() );
            const float3 angles{
                *rotation.tryAttribute<F32>( "x" ),
                *rotation.tryAttribute<F32>( "y" ),
                *rotation.tryAttribute<F32>( "z" )
            };
            const F32 scale = *settings.rootNode().child( "scale" ).tryValue<F32>();
            Assimp::Importer importer;
            const std::filesystem::path path = std::filesystem::path{"assets"} / "models" / name;
            const aiScene* scene = importer.ReadFile( path.string(), 0u );
            REQUIRE( scene != nullptr );
            REQUIRE( scene->mRootNode != nullptr );
            REQUIRE( DVDConverter::NormalizeScene( *scene, angles, scale ) );
            const auto makeSkeleton = [&]( const auto& self, const aiNode* node, Bone* parent ) -> Bone*
            {
                auto* bone = new Bone{ node->mName.C_Str(), parent };
                AnimUtils::TransformMatrix( node->mTransformation, bone->_localTransform );
                for ( U32 i = 0u; i < node->mNumChildren; ++i )
                {
                    self( self, node->mChildren[i], bone );
                }
                return bone;
            };
            Bone_uptr skeleton{ makeSkeleton( makeSkeleton, scene->mRootNode, nullptr ) };
            if ( scene->mNumAnimations > 0u )
            {
                U32 animationIndex = 0u;
                while ( animationIndex < scene->mNumAnimations && scene->mAnimations[animationIndex]->mDuration == 0. )
                {
                    ++animationIndex;
                }
                REQUIRE( animationIndex < scene->mNumAnimations );
                AnimEvaluator evaluator{ scene->mAnimations[animationIndex], animationIndex };
                evaluator.evaluate( 0.05, *skeleton );
            }
            const auto globalFor = [&]( const auto& self, Bone& bone ) -> mat4<F32>
            {
                return bone.parent() == nullptr ? bone._localTransform : bone._localTransform * self( self, *bone.parent() );
            };
            aiVector3D minimum{F32_MAX, F32_MAX, F32_MAX};
            aiVector3D maximum{-F32_MAX, -F32_MAX, -F32_MAX};
            aiVector3D animatedMinimum{F32_MAX, F32_MAX, F32_MAX};
            aiVector3D animatedMaximum{-F32_MAX, -F32_MAX, -F32_MAX};
            const aiMatrix4x4 inverseRoot = aiMatrix4x4{ scene->mRootNode->mTransformation }.Inverse();
            const auto visit = [&]( const auto& self, const aiNode* node, const aiMatrix4x4& parent ) -> void
            {
                const aiMatrix4x4 global = parent * node->mTransformation;
                for ( U32 i = 0u; i < node->mNumMeshes; ++i )
                {
                    const aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];
                    vector<aiVector3D> animated( mesh->mNumVertices );
                    for ( U32 b = 0u; b < mesh->mNumBones; ++b )
                    {
                        const aiBone& source = *mesh->mBones[b];
                        Bone* bone = skeleton->find( _ID( source.mName.C_Str() ) );
                        REQUIRE( bone != nullptr );
                        mat4<F32> offset;
                        AnimUtils::TransformMatrix( source.mOffsetMatrix, offset );
                        aiMatrix4x4 skin;
                        AnimUtils::TransformMatrix( offset * globalFor( globalFor, *bone ), skin );
                        for ( U32 w = 0u; w < source.mNumWeights; ++w )
                        {
                            const auto& weight = source.mWeights[w];
                            REQUIRE( weight.mVertexId < animated.size() );
                            animated[weight.mVertexId] += (skin * mesh->mVertices[weight.mVertexId]) * weight.mWeight;
                        }
                    }
                    for ( U32 v = 0u; v < mesh->mNumVertices; ++v )
                    {
                        const aiVector3D position = global * mesh->mVertices[v];
                        // Scene placement replaces the imported root; mesh leaves retain their local identity.
                        const aiVector3D animatedPosition = (inverseRoot * global) *
                            (mesh->mNumBones > 0u ? animated[v] : mesh->mVertices[v]);
                        for ( U8 axis = 0u; axis < 3u; ++axis )
                        {
                            minimum[axis] = std::min( minimum[axis], position[axis] );
                            maximum[axis] = std::max( maximum[axis], position[axis] );
                            animatedMinimum[axis] = std::min( animatedMinimum[axis], animatedPosition[axis] );
                            animatedMaximum[axis] = std::max( animatedMaximum[axis], animatedPosition[axis] );
                        }
                    }
                }
                for ( U32 i = 0u; i < node->mNumChildren; ++i )
                {
                    self( self, node->mChildren[i], global );
                }
            };
            visit( visit, scene->mRootNode, aiMatrix4x4{} );
            INFO( name << " bounds " << minimum.x << "," << minimum.y << "," << minimum.z << " : "
                       << maximum.x << "," << maximum.y << "," << maximum.z );
            CHECK( minimum.y == Catch::Approx( 0.f ).margin( 0.01f ) );
            CHECK( maximum.y > minHeight );
            CHECK( maximum.y < maxHeight );
            INFO( "animated bounds " << animatedMinimum.y << " : " << animatedMaximum.y );
            CHECK( animatedMinimum.y == Catch::Approx( 0.f ).margin( 0.15f ) );
            CHECK( animatedMaximum.y > minHeight );
            CHECK( animatedMaximum.y < maxHeight );
        }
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
            std::ofstream output{ directory / name, std::ios::binary };
            output.write( text.data(), to_I64( text.size() ) );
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
            std::ofstream output{ directory / name, std::ios::binary };
            output.write( text.data(), to_I64( text.size() ) );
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

        const auto writeCache = [&]( const size_t animationCount )
        {
            ByteBuffer buffer;
            buffer << Import::GEOMETRY_CACHE_VERSION;
            buffer << _ID( "BufferEntryPoint" );
            buffer << to_U32( sourceFiles.size() );
            for ( const string& file : sourceFiles )
            {
                buffer << file;
            }
            buffer << cachedHash;
            buffer << Str<256>{ "model.obj" };
            buffer << path;
            buffer << true;
            buffer << animationCount;
            REQUIRE( buffer.dumpToFile( path, "model.obj.DVDGeom" ) );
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

        SECTION( "Animated geometry loads warm; animation matching is separate from the geometry cache" )
        {
            writeCache( 2u );
            Import::ImportData data( path, "model.obj" );
            const string animFileName = Util::StringFormat( "{}.DVDAnim", Import::FlatGeometryCacheFileName( data ) );
            CHECK_FALSE( Import::AnimationCacheMatches( data, path ) );

            ByteBuffer legacyPayload;
            legacyPayload << to_U16( 1u );
            legacyPayload << cachedHash;
            REQUIRE( legacyPayload.dumpToFile( path, animFileName ) );
            CHECK_FALSE( Import::AnimationCacheMatches( data, path ) );

            ByteBuffer matching;
            matching << _ID( "DVDAnimId" );
            matching << Import::GeometryCacheByteBufferVersion();
            matching << Str<256>{ "model.obj" };
            matching << path;
            REQUIRE( matching.dumpToFile( path, animFileName ) );
            CHECK( Import::AnimationCacheMatches( data, path ) );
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

    TEST_CASE( "WarScene MD5 submeshes reuse their shared bone bindings", "[mesh_import][render_smoke]" )
    {
        using namespace DVDConverter::detail;

        const std::filesystem::path model = std::filesystem::path{ "assets" } / "models" / "Bob.md5mesh";
        Assimp::Importer importer;
        const aiScene* scene = importer.ReadFile( model.string(), 0u );
        INFO( importer.GetErrorString() );
        REQUIRE( scene != nullptr );
        REQUIRE( scene->mNumMeshes > 1u );

        std::vector<std::unique_ptr<Bone>> bones;
        U16 nextBoneIndex = 0u;
        U32 sharedBindings = 0u;
        for ( U32 meshIndex = 0u; meshIndex < scene->mNumMeshes; ++meshIndex )
        {
            const aiMesh* mesh = scene->mMeshes[meshIndex];
            for ( U32 boneIndex = 0u; boneIndex < mesh->mNumBones; ++boneIndex )
            {
                const aiBone* sourceBone = mesh->mBones[boneIndex];
                const U64 nameHash = _ID( sourceBone->mName.C_Str() );
                const auto existing = std::find_if( bones.begin(), bones.end(), [nameHash]( const auto& bone )
                {
                    return bone->nameHash() == nameHash;
                } );
                Bone* bone = nullptr;
                if ( existing == bones.end() )
                {
                    bones.emplace_back( std::make_unique<Bone>( sourceBone->mName.C_Str(), nullptr ) );
                    bone = bones.back().get();
                }
                else
                {
                    bone = existing->get();
                }

                mat4<F32> offset;
                AnimUtils::TransformMatrix( sourceBone->mOffsetMatrix, offset );
                const BoneBindingStatus status = RegisterBoneBinding( *bone, offset, nextBoneIndex );
                INFO( "mesh=" << meshIndex << " bone=" << sourceBone->mName.C_Str() );
                REQUIRE( ( status == BoneBindingStatus::REGISTERED || status == BoneBindingStatus::REUSED ) );
                if ( status == BoneBindingStatus::REUSED )
                {
                    ++sharedBindings;
                }
            }
        }

        CHECK( sharedBindings > 0u );
        CHECK( nextBoneIndex == bones.size() );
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

        constexpr std::array<F32, Import::MAX_LOD_LEVELS> expectedRatios{ 1.f, 0.75f, 0.5f, 0.25f };
        for ( U8 lod = 1u; lod < subMesh._lodCount; ++lod )
        {
            CAPTURE( lod );
            const size_t lodIndexCount = subMesh._indices[lod].size();
            CHECK( lodIndexCount % 3u == 0u );
            CHECK( lodIndexCount <= to_size( to_F32( sourceIndexCount ) * expectedRatios[lod] ) );
            CHECK( to_F32( lodIndexCount ) <= to_F32( subMesh._indices[lod - 1u].size() ) * 0.95f );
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

        SECTION( "Repeat-wrapped whole-unit translations fold when rotation is zero" )
        {
            UVTransform transform{};
            REQUIRE( UVTransformFromAssimp( float2{ 1.f, 0.f }, float2{ 0.5f, 1.f }, 0.f, TextureWrap::REPEAT, TextureWrap::REPEAT, transform ) );
            CHECK( transform._offset.x == Catch::Approx( 0.f ).margin( 1e-6 ) );
            const float2 result = ApplyAffine( ToAffine( transform ), float2{ 0.25f, 0.f } );
            CHECK( result.x == Catch::Approx( 0.375f ).margin( 1e-5 ) );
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

    TEST_CASE( "Imported glTF textures keep their UV set and their own transform", "[mesh_import][materials][uv_transform][gltf_samples]" )
    {
        using namespace DVDConverter::detail;

        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedImportDirectory embedded;

        const auto loadMaterials = [&embedded]( const ResourcePath& directory, const char* fileName, Assimp::Importer& importer )
        {
            const ResourcePath path = directory / fileName;
            const aiScene* scene = importer.ReadFile( string{ path.string() }.c_str(), 0u );
            REQUIRE( scene != nullptr );

            TextureSearch search
            {
                ._modelDirectory = directory,
                ._textureFolderName = getTopLevelFolderName( directory ),
                ._embeddedDirectory = embedded._path / fileName
            };

            vector<std::pair<string, Import::MaterialData>> materials;
            for ( U32 i = 0u; i < scene->mNumMaterials; ++i )
            {
                Import::MaterialData material;
                LoadSubMeshMaterial( material, scene, search, to_U16( i ), Str<128>( "test_material" ), GeometryFormat::GLTF, true );
                materials.emplace_back( scene->mMaterials[i]->GetName().C_Str(), material );
            }
            return std::make_pair( scene, materials );
        };

        SECTION( "MultiUVTest samples its emissive texture from the second UV set" )
        {
            Assimp::Importer importer;
            const auto [scene, materials] = loadMaterials( ResourcePath{ "assets/models/glTF-Sample-Assets/Models/MultiUVTest/glTF-Binary" }, "MultiUVTest.glb", importer );
            REQUIRE( materials.size() >= 1u );
            const Import::MaterialData& material = materials.front().second;
            CHECK( material._textures[to_base( TextureSlot::UNIT0 )].uvSet() == 0u );
            CHECK( material._textures[to_base( TextureSlot::EMISSIVE )].uvSet() == 1u );
            CHECK( Import::SamplesUVSet( material, 1u ) );
            REQUIRE( scene->mNumMeshes >= 1u );
            CHECK( scene->mMeshes[0]->mTextureCoords[1] != nullptr );
        }

        SECTION( "TextureTransformTest gives each material its authored transform" )
        {
            Assimp::Importer importer;
            const auto materials = loadMaterials( ResourcePath{ "assets/models/glTF-Sample-Assets/Models/TextureTransformTest/glTF" }, "TextureTransformTest.gltf", importer ).second;

            const std::pair<const char*, UVTransform> expected[]
            {
                { "Offset U",   UVTransform{ ._offset = { 0.5f, 0.f } } },
                { "Offset V",   UVTransform{ ._offset = { 0.f, 0.5f } } },
                { "Offset UV",  UVTransform{ ._offset = { 0.5f, 0.5f } } },
                { "Rotation",   UVTransform{ ._rotation = 0.39269908169872414f } },
                { "Scale",      UVTransform{ ._scale = { 1.5f, 1.5f } } },
                { "All",        UVTransform{ ._offset = { -0.2f, -0.1f }, ._scale = { 1.5f, 1.5f }, ._rotation = 0.3f } },
                { "Correct",    UVTransform{} }
            };

            for ( const auto& [name, transform] : expected )
            {
                CAPTURE( name );
                const auto it = std::ranges::find_if( materials, [name]( const auto& entry ) { return entry.first == name; } );
                REQUIRE( it != materials.end() );
                const Import::TextureEntry& albedo = it->second._textures[to_base( TextureSlot::UNIT0 )];
                REQUIRE_FALSE( albedo.textureName().empty() );
                CHECK( albedo.uvSet() == 0u );
                CheckSameTransform( albedo.uvTransform(), transform );
            }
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
            BuildBlock( transforms, hasTexture, DielectricSpecular{}, block );
            CHECK( block.empty() );
        }

        SECTION( "Transformed slots follow the header in slot order" )
        {
            transforms[1] = UVTransform{ ._offset = { 0.5f, 0.f }, ._scale = { 2.f, 1.f }, ._rotation = 0.25f };
            transforms[4] = UVTransform{ ._scale = { 30.f, -30.f } };
            BuildBlock( transforms, hasTexture, DielectricSpecular{}, block );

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
            BuildBlock( transforms, hasTexture, specular, block );

            REQUIRE( block.size() == HEADER_SIZE + DIELECTRIC_SPECULAR_STRIDE );
            CHECK( std::bit_cast<U32>( block[0].x ) == to_base( Feature::DIELECTRIC_SPECULAR ) );
            CHECK( std::bit_cast<U32>( block[0].y ) == 0u );
            CHECK( block[1] == expectedSpecular );
        }

        SECTION( "Dielectric specular terms follow the transforms" )
        {
            transforms[2] = UVTransform{ ._offset = { 0.f, 0.5f } };
            transforms[5] = UVTransform{ ._rotation = 1.f };
            BuildBlock( transforms, hasTexture, specular, block );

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
            BuildBlock( transforms, hasTexture, unclamped, block );

            REQUIRE( block.size() == HEADER_SIZE + DIELECTRIC_SPECULAR_STRIDE );
            // An IOR of 0 reflects everything (KHR_materials_ior keeps it for backward compatibility)
            CHECK( IORReflectance( 0.f ) == 1.f );
            CHECK( block[1] == float4{ 40.f, 0.f, 3.f, 0.f } );
        }
    }

    TEST_CASE( "The default dielectric specular terms are the shader's fallback", "[materials]" )
    {
        using namespace MaterialExtensions;

        CHECK( DielectricSpecular{}.isDefault() );
        CHECK( IORReflectance( 1.5f ) == Catch::Approx( 0.04f ) );
        CHECK_FALSE( DielectricSpecular{ ._factor = 0.f }.isDefault() );
        CHECK_FALSE( DielectricSpecular{ ._colour = { 1.f, 0.5f, 1.f } }.isDefault() );
        CHECK_FALSE( DielectricSpecular{ ._ior = 1.f }.isDefault() );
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
            // Empty source list: hash validation fails before identity is considered, so a warm load
            // still misses while preserving the caller's requested name and path.
            buffer << U32{ 0u };
            buffer << U64{ 0u };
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

        assertRejected( underscoredName, nestedPath, nestedFlat );
        assertRejected( nestedName, nestedPath, underscoredFlat );
        assertRejected( nestedName, wrongPath, nestedFlat );

        ByteBuffer staleVersion;
        staleVersion << U16{ to_U16( Import::GeometryCacheByteBufferVersion() + 1u ) };
        staleVersion << _ID( "BufferEntryPoint" );
        staleVersion << U32{ 0u };
        staleVersion << U64{ 0u };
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
