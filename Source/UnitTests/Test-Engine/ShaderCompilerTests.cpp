/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Geometry/Material/Headers/Material.h"
#include "UnitTests/Test-Engine/ConsoleScope.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/OcclusionCullDispatch.h"
#include "Platform/Video/RenderBackend/None/Headers/NonePlaceholderObjects.h"
#include "Platform/Video/RenderBackend/OpenGL/Shaders/Headers/glShader.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkResources.h"
#include "Platform/Video/Shaders/Headers/GLSLToSPIRV.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Shaders/glsw/Headers/glsw.h"
#include "Rendering/HeatHaze/Headers/HeatHaze.h"
#include "Rendering/Lighting/Headers/ClusteredLighting.h"

#include <glslang/Include/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <spirv-reflect/spirv_reflect.h>

#include <iostream>

#if defined(IS_WINDOWS_BUILD) && defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

namespace Divide
{
namespace Attorney
{
    class ShaderProgramTestAccess
    {
    public:
        static void InitAtomLocations() { ShaderProgram::InitAtomLocations(); }
        static bool InitThread( const RenderAPI api, const Configuration& config ) { return ShaderProgram::InitShaderThread( api, config ); }
        static bool InitGLSW( const RenderAPI api, const Configuration& config ) { return ShaderProgram::InitGLSW( api, config ); }
        static ShaderProgram::BindingSetData& Bindings() { return ShaderProgram::s_bindingsPerSet; }
        static auto& BindingSlots() { return ShaderProgram::s_bindingSlots; }
        static void RegisterSetLayoutBinding( const DescriptorSetUsage usage, const U8 slot, const DescriptorSetBindingType type, const ShaderStageVisibility visibility )
        {
            ShaderProgram::RegisterSetLayoutBinding( usage, slot, type, visibility );
        }
        static bool IsStorageBindingWithinLimit( const RenderAPI api, const U8 binding, const U32 limit )
        {
            return ShaderProgram::IsStorageBindingWithinLimit( api, binding, limit );
        }
        static ResourcePath& CommonAtomLocation() { return ShaderProgram::shaderAtomLocationPrefix[to_base( ShaderType::COUNT )]; }

        static void ExpandIncludes( string& source, eastl::vector_set<U64>& atoms )
        {
            ShaderProgram::PreprocessIncludes( "shader test", source, atoms );
        }

        static void Parse( const RenderAPI api, const ModuleDefines& defines, ShaderProgram::LoadData& data,
                           eastl::vector_set<U64>& atoms, ShaderProgram::UniformBlockLayouts& uniformBlocks )
        {
            ShaderProgram::loadAndParseGLSL( "shader test", api, defines, data, uniformBlocks, atoms );
        }

        static void Parse( const RenderAPI api, const ModuleDefines& defines, ShaderProgram::LoadData& data,
                           eastl::vector_set<U64>& atoms )
        {
            ShaderProgram::UniformBlockLayouts uniformBlocks{};
            Parse( api, defines, data, atoms, uniformBlocks );
        }

        static U8 FindUniformBlockIndex( const ShaderProgram::UniformBlockLayouts& uniformBlocks,
                                         const Reflection::UniformsSet& uniforms )
        {
            return ShaderProgram::FindUniformBlockIndex( uniformBlocks, uniforms );
        }

        static bool CachedUniformBlockMatches( const ShaderProgram::UniformBlockLayouts& uniformBlocks,
                                               const ShaderProgram::LoadData& data, U8& blockIndex )
        {
            return ShaderProgram::CachedUniformBlockMatches( uniformBlocks, data, blockIndex );
        }

        static Reflection::PushConstantsState DetectPushConstantsUsage( const string& source, const RenderAPI api )
        {
            return ShaderProgram::DetectPushConstantsUsage( source, api );
        }

        static bool RefreshSourceHash( const ResourcePath& directory, const std::string_view fileName )
        {
            return ShaderProgram::RefreshSourceHash( directory, fileName );
        }
        static void SetSourceHash( const U64 nameHash, const U64 contentHash ) { ShaderProgram::SetSourceHash( nameHash, contentHash ); }
        static void ClearSourceHashes() { ShaderProgram::ClearSourceHashes(); }
        static void HashShaderSources() { ShaderProgram::HashShaderSources(); }
        static bool SourceFingerprint( const std::string_view sourceFile, const eastl::vector_set<U64>& atomIDs, U64& fingerprintOut )
        {
            return ShaderProgram::SourceFingerprint( sourceFile, atomIDs, fingerprintOut );
        }

        static bool ReadCachedSPIRV( std::istream& stream, std::vector<SpvWord>& spirv )
        {
            return ShaderProgram::ReadCachedSPIRV( stream, spirv );
        }

        static void ClearAtoms()
        {
            ShaderProgram::s_atoms.clear();
        }

        static void EraseAtom( const U64 atomID ) { ShaderProgram::EraseAtom( atomID ); }

        static void QueueRecompile( ShaderProgram* program ) { ShaderProgram::QueueRecompile( program ); }
        static auto& RecompileQueue() { return ShaderProgram::s_recompileQueue.get_container(); }
        static auto& FailedRecompileQueue() { return ShaderProgram::s_recompileFailedQueue.get_container(); }
        static void DropQueuedRecompiles( const ShaderProgram* program ) { ShaderProgram::DropQueuedRecompiles( program ); }
        static void RebuildAllShaders() { ShaderProgram::RebuildAllShaders(); }
        static auto& Programs() { return ShaderProgram::s_shaderPrograms; }
        static Handle<ShaderProgram> RetainRegisteredProgram( const ShaderProgram* program ) { return ShaderProgram::RetainRegisteredProgram( program ); }
    };
}

namespace
{
    /// A uniquely named folder under the system temp directory, removed with everything in it
    struct ScopedTempDirectory
    {
        explicit ScopedTempDirectory( const std::string_view prefix )
            : _path( getTemporaryDirectory() / Util::StringFormat( "{}{}", prefix, std::chrono::steady_clock::now().time_since_epoch().count() ) )
        {
            REQUIRE( createDirectory( _path ) == FileError::NONE );
        }

        ~ScopedTempDirectory()
        {
            CHECK( removeDirectory( _path ) == FileError::NONE );
        }

        ScopedTempDirectory( const ScopedTempDirectory& ) = delete;
        ScopedTempDirectory& operator=( const ScopedTempDirectory& ) = delete;

        ResourcePath _path;
    };

    struct NonInteractiveAssertions
    {
#if defined(IS_WINDOWS_BUILD) && defined(_MSC_VER) && defined(_DEBUG)
        NonInteractiveAssertions()
            : _errorMode( _set_error_mode( _REPORT_ERRMODE ) )
            , _abortBehavior( _set_abort_behavior( 0, 0 ) )
            , _errorReportMode( _CrtSetReportMode( _CRT_ERROR, _CRTDBG_REPORT_MODE ) )
            , _errorReportFile( _CrtSetReportFile( _CRT_ERROR, _CRTDBG_REPORT_FILE ) )
            , _assertReportMode( _CrtSetReportMode( _CRT_ASSERT, _CRTDBG_REPORT_MODE ) )
            , _assertReportFile( _CrtSetReportFile( _CRT_ASSERT, _CRTDBG_REPORT_FILE ) )
        {
            _saved = _errorMode != -1 && _errorReportMode != -1 && _assertReportMode != -1 &&
                     _errorReportFile != _CRTDBG_HFILE_ERROR && _assertReportFile != _CRTDBG_HFILE_ERROR;
            if ( _saved )
            {
                _ready = _set_error_mode( _OUT_TO_STDERR ) != -1 &&
                         _CrtSetReportFile( _CRT_ERROR, _CRTDBG_FILE_STDERR ) != _CRTDBG_HFILE_ERROR &&
                         _CrtSetReportMode( _CRT_ERROR, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG ) != -1 &&
                         _CrtSetReportFile( _CRT_ASSERT, _CRTDBG_FILE_STDERR ) != _CRTDBG_HFILE_ERROR &&
                         _CrtSetReportMode( _CRT_ASSERT, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG ) != -1;
                _set_abort_behavior( 0, _CALL_REPORTFAULT );
            }
        }

        ~NonInteractiveAssertions()
        {
            if ( _saved )
            {
                _set_error_mode( _errorMode );
                _set_abort_behavior( _abortBehavior, _WRITE_ABORT_MSG | _CALL_REPORTFAULT );
                _CrtSetReportFile( _CRT_ERROR, _errorReportFile );
                _CrtSetReportMode( _CRT_ERROR, _errorReportMode );
                _CrtSetReportFile( _CRT_ASSERT, _assertReportFile );
                _CrtSetReportMode( _CRT_ASSERT, _assertReportMode );
            }
        }

        int _errorMode;
        unsigned int _abortBehavior;
        int _errorReportMode;
        _HFILE _errorReportFile;
        int _assertReportMode;
        _HFILE _assertReportFile;
        bool _saved{ false };
        bool _ready{ false };
#else
        bool _ready{ true };
#endif
    };

    struct ShaderCompilerLifetime
    {
        ShaderCompilerLifetime() : _ownsInitialization( !SpirvHelper::s_isInit )
        {
            if ( _ownsInitialization )
            {
                SpirvHelper::Init();
            }
        }

        ~ShaderCompilerLifetime()
        {
            if ( _ownsInitialization )
            {
                SpirvHelper::Finalize();
            }
        }

        bool _ownsInitialization;
    };
}

namespace
{
    namespace SSAOCompositionFixture
    {
        using vec3 = float3;
        using vec4 = float4;
        using std::abs;
        using std::exp;
        using std::max;
        using std::min;

        struct NodeMaterialData {};
        struct IBLGradients {};
        struct PBRMaterial
        {
            vec3 _emissive;
            F32 _roughness;
        };
        struct FogDetails
        {
            vec4 _colourAndDensity;
            vec4 _colourSunScatter;
        };
        struct Varyings
        {
            vec4 _vertexW;
        };

        constexpr F32 M_EPSILON = 1e-5f;
        vec3 dvd_CameraPosition{};
        FogDetails dvd_fogDetails{};
        Varyings VAR{};
        vec3 indirect{};
        vec3 direct{};
        F32 visibility = 1.f;

        F32 dot( const vec3& a, const vec3& b ) { return a.dot( b ); }
        F32 length( const vec3& v ) { return v.length(); }
        F32 Saturate( const F32 x ) { return max( 0.f, min( x, 1.f ) ); }
        vec3 mix( const vec3& a, const vec3& b, const F32 weight ) { return a * ( 1.f - weight ) + b * weight; }
        // GLSL min works per component; std::min would pick one whole vector.
        vec3 min( const vec3& a, const vec3& b ) { return vec3{ min( a.x, b.x ), min( a.y, b.y ), min( a.z, b.z ) }; }
        U32 dvd_ProbeIndex( const NodeMaterialData& ) { return 0u; }
        bool dvd_ReceivesShadows( const NodeMaterialData& ) { return true; }
        // ApplyIBL owns ambient occlusion and screen-space reflections: see the IBL composition tests below.
        vec3 ApplyIBL( const PBRMaterial&, const vec3&, const vec3&, F32, const vec3&, U32,
                       const vec4&, const vec4&, const IBLGradients& ) { return indirect * visibility; }
        vec3 getLightContribution( const PBRMaterial& material, const vec3&, const vec3&, bool,
                                   const vec4&, const vec4&, const vec3& input )
        {
            return input + direct + material._emissive;
        }
        F32 dvd_HazeGlowStart{ 0.f };
        F32 getHazeCloudVisibility( const vec3&, F32 ) { return 1.f; }
        F32 getHazeSunPhase( const vec3& ) { return 0.5f; }

#define _MATERIAL_DATA_FRAG_
#define _LIGHTING_CALC_FRAG_
#define in
#include "../../../Assets/Shaders/glsl/fragmentatoms/BRDF.frag"
#undef in
#undef _BRDF_FRAG_
#undef _LIGHTING_CALC_FRAG_
#undef _MATERIAL_DATA_FRAG_
    }

    namespace IBLCompositionFixture
    {
        using ivec2 = int2;
        using vec2 = float2;
        using vec3 = float3;
        using vec4 = float4;
        using std::abs;
        using std::exp2;
        using std::max;
        using std::min;
        using std::pow;

        F32 Saturate( const F32 x ) { return max( 0.f, min( x, 1.f ) ); }
        F32 smoothstep( const F32 edge0, const F32 edge1, const F32 x )
        {
            const F32 t = Saturate( ( x - edge0 ) / ( edge1 - edge0 ) );
            return t * t * ( 3.f - 2.f * t );
        }

#define in
#include "../../../Assets/Shaders/glsl/common/iblComposition.cmn"
#undef in
    }

    namespace PBRTermsFixture
    {
        using std::max;
        using std::min;
        using std::sqrt;

        constexpr F32 INV_M_PI = 0.31830988618379067153f;
        constexpr F32 SPECULAR_AA_PIXEL_VARIANCE = Config::SPECULAR_AA_PIXEL_VARIANCE;
        constexpr F32 SPECULAR_AA_MAX_KERNEL = Config::SPECULAR_AA_MAX_KERNEL;

        F32 Squared( const F32 x ) { return x * x; }
        F32 Saturate( const F32 x ) { return max( 0.f, min( x, 1.f ) ); }
        F32 mix( const F32 a, const F32 b, const F32 t ) { return a + ( b - a ) * t; }

#define in
#include "../../../Assets/Shaders/glsl/common/pbrTerms.cmn"
#undef in

        struct Albedo
        {
            F32 _diffuse = 0.f;
            F32 _specular = 0.f;
        };

        // The share of a directional light's energy each lobe sends back, summed over every light direction.
        Albedo DirectionalAlbedo( const F32 roughness, const F32 NdotV )
        {
            constexpr U32 polarSteps = 128u;
            constexpr U32 azimuthSteps = 256u;
            constexpr F32 pi = 3.14159265358979323846f;
            const F32 polarStep = 0.5f * pi / to_F32( polarSteps );
            const F32 azimuthStep = 2.f * pi / to_F32( azimuthSteps );

            const F32 viewX = sqrt( 1.f - NdotV * NdotV );
            Albedo albedo{};
            for ( U32 i = 0u; i < polarSteps; ++i )
            {
                const F32 polar = ( to_F32( i ) + 0.5f ) * polarStep;
                const F32 sinPolar = std::sin( polar );
                const F32 NdotL = std::cos( polar );
                for ( U32 j = 0u; j < azimuthSteps; ++j )
                {
                    const F32 lightX = sinPolar * std::cos( ( to_F32( j ) + 0.5f ) * azimuthStep );
                    const F32 lightY = sinPolar * std::sin( ( to_F32( j ) + 0.5f ) * azimuthStep );
                    const F32 halfLength = sqrt( Squared( viewX + lightX ) + Squared( lightY ) + Squared( NdotV + NdotL ) );
                    const F32 NdotH = ( NdotV + NdotL ) / halfLength;
                    const F32 LdotH = ( lightX * ( viewX + lightX ) + lightY * lightY + NdotL * ( NdotV + NdotL ) ) / halfLength;
                    const F32 solidAngle = sinPolar * polarStep * azimuthStep;
                    albedo._diffuse += BurleyDiffuse( roughness, NdotV, NdotL, LdotH ) * solidAngle;
                    albedo._specular += SpecularGGX( roughness, NdotV, NdotL, NdotH ) * solidAngle;
                }
            }
            return albedo;
        }
    }
}

TEST_CASE( "Direct lighting terms use the squared roughness and never reflect more than they receive", "[shader][pbr]" )
{
    using namespace PBRTermsFixture;

    SECTION( "The GGX width is the perceptual roughness squared, with a floor that keeps a mirror finite" )
    {
        CHECK( getGGXAlpha( 0.5f ) == Catch::Approx( 0.25f ) );
        CHECK( getGGXAlpha( 1.f ) == Catch::Approx( 1.f ) );
        CHECK( getGGXAlpha( 0.f ) > 0.f );
        CHECK( std::isfinite( SpecularGGX( 0.f, 1.f, 1.f, 1.f ) ) );
        // At normal incidence the lobe peaks at 1 / (4 * PI * alpha^2)
        CHECK( SpecularGGX( 0.5f, 1.f, 1.f, 1.f ) == Catch::Approx( 1.f / ( 4.f * 3.14159265f * 0.0625f ) ) );
    }
    SECTION( "Neither lobe gains energy at any roughness or view angle" )
    {
        for ( const F32 roughness : { 0.3f, 0.5f, 1.f } )
        {
            for ( const F32 NdotV : { 0.1f, 0.5f, 1.f } )
            {
                const Albedo albedo = DirectionalAlbedo( roughness, NdotV );
                CAPTURE( roughness, NdotV );
                CHECK( albedo._diffuse <= 1.f );
                CHECK( albedo._specular <= 1.f );
            }
        }
    }
    SECTION( "The lobes keep their reference energy" )
    {
        // Values from integrating the reference GGX and renormalised Burley terms over the hemisphere.
        // A lobe built on roughness instead of its square, or the original Burley term, lands well outside the margin.
        CHECK( DirectionalAlbedo( 0.5f, 1.f )._specular == Catch::Approx( 0.916f ).margin( 0.01f ) );
        CHECK( DirectionalAlbedo( 1.f, 1.f )._specular == Catch::Approx( 0.307f ).margin( 0.01f ) );
        CHECK( DirectionalAlbedo( 1.f, 0.1f )._diffuse == Catch::Approx( 0.914f ).margin( 0.01f ) );
        CHECK( DirectionalAlbedo( 0.f, 1.f )._diffuse == Catch::Approx( 0.952f ).margin( 0.01f ) );
    }
}

TEST_CASE( "Specular anti-aliasing widens roughness by how far the normal turns across a pixel", "[shader][pbr]" )
{
    using namespace PBRTermsFixture;

    // A normal that turns 0.02 per pixel along each screen axis.
    constexpr F32 gentleTurn = 2.f * 0.02f * 0.02f;
    // A normal that turns further than the cap allows for.
    constexpr F32 sharpTurn = 4.f;

    SECTION( "A surface whose normal does not turn keeps its roughness" )
    {
        for ( const F32 roughness : { 0.f, 0.1f, 0.5f, 1.f } )
        {
            CAPTURE( roughness );
            CHECK( FilterRoughness( roughness, 0.f ) == Catch::Approx( roughness ).margin( 1e-6f ) );
        }
    }
    SECTION( "The kernel is twice the pixel variance times the turn, added to the squared GGX width" )
    {
        // 2 * 0.25 * 0.0008 = 0.0004 on a mirror: perceptual roughness 0.0004 ^ (1 / 4)
        CHECK( FilterRoughness( 0.f, gentleTurn ) == Catch::Approx( 0.141421f ).margin( 1e-4f ) );
        // 0.5 ^ 4 + 0.0004 = 0.0629
        CHECK( FilterRoughness( 0.5f, gentleTurn ) == Catch::Approx( 0.500798f ).margin( 1e-4f ) );
    }
    SECTION( "Roughness only ever rises, and rises with the turn" )
    {
        for ( const F32 roughness : { 0.f, 0.2f, 0.6f, 1.f } )
        {
            CAPTURE( roughness );
            const F32 gentle = FilterRoughness( roughness, gentleTurn );
            const F32 sharp = FilterRoughness( roughness, sharpTurn );
            CHECK( gentle >= roughness );
            CHECK( sharp >= gentle );
            CHECK( sharp <= 1.f );
        }
        CHECK( FilterRoughness( 0.2f, gentleTurn ) - 0.2f > FilterRoughness( 0.6f, gentleTurn ) - 0.6f );
    }
    SECTION( "The cap keeps a sharply curved mirror from turning fully rough" )
    {
        const F32 cappedMirror = FilterRoughness( 0.f, sharpTurn );
        CHECK( cappedMirror > FilterRoughness( 0.f, gentleTurn ) );
        CHECK( cappedMirror < 1.f );
        CHECK( FilterRoughness( 0.f, 100.f * sharpTurn ) == Catch::Approx( cappedMirror ) );
    }
}

TEST_CASE( "Probe lighting conserves energy and keeps occlusion off reflected radiance", "[shader][ibl]" )
{
    using namespace IBLCompositionFixture;

    const auto checkColour = []( const float3& actual, const float3& expected )
    {
        CHECK( actual.r == Catch::Approx( expected.r ) );
        CHECK( actual.g == Catch::Approx( expected.g ) );
        CHECK( actual.b == Catch::Approx( expected.b ) );
    };

    const float3 white{ 1.f };
    const float3 black{ 0.f };
    // Split-sum scale and bias as the BRDF LUT returns them: their sum falls as the surface gets rougher.
    const float2 smoothBRDF{ 0.95f, 0.05f };
    const float2 roughBRDF{ 0.45f, 0.05f };

    SECTION( "A white metal in a white furnace reflects everything at any roughness" )
    {
        checkColour( combineIBL( black, white, 1.f, white, smoothBRDF, white, white, 1.f ), white );
        checkColour( combineIBL( black, white, 1.f, white, roughBRDF, white, white, 1.f ), white );
    }
    SECTION( "A white dielectric never reflects more than it receives, and a rough one gets its lost specular back" )
    {
        const float3 diffuse{ 0.96f };
        const float3 F0{ 0.04f };
        const float3 result = combineIBL( diffuse, F0, 1.f, F0, roughBRDF, white, white, 1.f );
        const F32 singleScatterOnly = 0.04f * roughBRDF.x + roughBRDF.y;
        CHECK( result.r <= 1.f );
        CHECK( result.r > singleScatterOnly + 0.96f * ( 1.f - singleScatterOnly ) );
    }
    SECTION( "Occlusion removes irradiance but not the reflected radiance it is given" )
    {
        const float3 reflected{ 10.f, 6.f, 2.f };
        const float3 F0{ 0.5f };
        const float3 singleScatter = F0 * roughBRDF.x + float3{ roughBRDF.y };
        checkColour( combineIBL( float3{ 0.3f }, F0, 1.f, F0, roughBRDF, white, reflected, 0.f ), singleScatter * reflected );
    }
    SECTION( "A glTF dielectric with no specular sends everything it receives to its diffuse lobe" )
    {
        const float3 diffuse{ 0.5f };
        checkColour( combineIBL( diffuse, black, 0.f, black, roughBRDF, white, white, 1.f ), diffuse );
        checkColour( combineIBL( diffuse, black, 0.f, black, smoothBRDF, white, float3{ 8.f }, 1.f ), diffuse );
    }
    SECTION( "A lower grazing reflectance removes reflected light and never adds any" )
    {
        const float3 diffuse{ 0.96f };
        const float3 F0{ 0.01f };
        const float3 full = combineIBL( diffuse, F0, 1.f, F0, roughBRDF, black, white, 1.f );
        const float3 quarter = combineIBL( diffuse, F0, 0.25f, F0, roughBRDF, black, white, 1.f );
        CHECK( quarter.r < full.r );
        CHECK( quarter.r == Catch::Approx( 0.01f * roughBRDF.x + 0.25f * roughBRDF.y ) );
    }
    SECTION( "Specular occlusion stays between none and all" )
    {
        for ( const F32 roughness : { 0.f, 0.5f, 1.f } )
        {
            for ( const F32 NdotV : { 0.05f, 0.5f, 1.f } )
            {
                CHECK( getSpecularOcclusion( NdotV, 1.f, roughness ) == Catch::Approx( 1.f ) );
                CHECK( getSpecularOcclusion( NdotV, 0.f, roughness ) == Catch::Approx( 0.f ) );
                const F32 partial = getSpecularOcclusion( NdotV, 0.5f, roughness );
                CHECK( partial >= 0.f );
                CHECK( partial <= 1.f );
            }
        }
        // Reference value with the lobe width taken as the roughness squared
        CHECK( getSpecularOcclusion( 0.3f, 0.5f, 0.15f ) == Catch::Approx( 0.4167f ).margin( 0.001f ) );
    }
    SECTION( "Screen-space hits replace mirror reflections and leave rough surfaces to the probes" )
    {
        CHECK( getSSRWeight( 1.f, 0.f ) == Catch::Approx( 1.f ) );
        CHECK( getSSRWeight( 0.25f, 0.1f ) == Catch::Approx( 0.25f ) );
        CHECK( getSSRWeight( 4.f, 0.f ) == Catch::Approx( 1.f ) );
        CHECK( getSSRWeight( 1.f, 0.3f ) == Catch::Approx( 1.f ) );
        CHECK( getSSRWeight( 1.f, 0.6f ) == Catch::Approx( 0.f ) );
        CHECK( getSSRWeight( 1.f, 1.f ) == Catch::Approx( 0.f ) );
        CHECK( getSSRWeight( 1.f, 0.5f ) < getSSRWeight( 1.f, 0.4f ) );
    }
}

TEST_CASE( "Rough screen-space reflections need support from the depth-tested hit", "[shader][ibl][ssr]" )
{
    using namespace IBLCompositionFixture;

    SECTION( "Sharp reflections and directly hit emitters keep their confidence" )
    {
        CHECK( getSSRHistoryConfidence( 0.01f, 100.f, 0.f, 0.f ) == 1.f );
        CHECK( getSSRHistoryConfidence( 100.f, 10.f, 4.f, 0.f ) == 1.f );
        CHECK( getSSRHistoryConfidence( 0.f, 0.f, 4.f, 0.f ) == 1.f );
        CHECK( getSSRHistoryConfidence( 1.f, 1.5f, 4.f, 0.f ) == 1.f );
    }
    SECTION( "A steep continuous plane has no foreground step" )
    {
        const int2 texel{ 1, 1 };
        const int2 size{ 3, 3 };
        CHECK( getSSRForegroundGap( 10.f, float4{ 9.89f, 10.11f, 9.f, 12.f }, texel, size ) == 0.f );
        CHECK( getSSRForegroundGap( 10.f, float4{ 9.89f, 10.11f, 8.f, 10.f }, texel, size ) == Catch::Approx( 2.f ) );
    }
    SECTION( "Only complete pairs can reveal a foreground step at a history border" )
    {
        const int2 size{ 5, 3 };
        const int2 lastColumn{ 4, 1 };
        const F32 gap = getSSRForegroundGap( 10.f, float4{ 9.8f, 10.f, 10.f, 10.f }, lastColumn, size );
        CHECK( getSSRHistoryConfidence( 1.f, 1.f, 2.f, gap / 0.1f ) == 1.f );
        CHECK( getSSRForegroundGap( 10.f, float4{ 9.8f, 10.f, 8.f, 10.f }, lastColumn, size ) == Catch::Approx( 2.f ) );
        CHECK( getSSRForegroundGap( 10.f, float4{ 8.f, 10.f, 10.f, 7.f }, int2{ 2, 0 }, size ) == Catch::Approx( 2.f ) );
        CHECK( getSSRForegroundGap( 10.f, float4{ 10.f, 9.f, 8.f, 10.f }, int2{ 0, 2 }, size ) == 0.f );
    }
    SECTION( "A nearer silhouette invalidates a mixed texel for rough reflections only" )
    {
        CHECK( getSSRHistoryConfidence( 10.f, 10.f, 4.f, 2.f ) == 0.f );
        CHECK( getSSRHistoryConfidence( 10.f, 10.f, 0.f, 2.f ) == 1.f );
        CHECK( getSSRHistoryConfidence( 10.f, 10.f, 4.f, -2.f ) == 1.f );
    }
    SECTION( "A bright neighbour cannot dominate a dark hit at coarse levels" )
    {
        const F32 confidence = getSSRHistoryConfidence( 1.f, 10.f, 4.f, 0.f );
        CHECK( confidence > 0.f );
        CHECK( confidence < 1.f );
        CHECK( getSSRHistoryConfidence( 0.1f, 1.f, 4.f, 0.f ) == Catch::Approx( confidence ) );
        CHECK( getSSRHistoryConfidence( 1.f, 100.f, 4.f, 0.f ) * 100.f < confidence * 10.f );
        CHECK( getSSRHistoryConfidence( 0.f, 100.f, 4.f, 0.f ) == 0.f );
    }
}

TEST_CASE( "Screen-space hits on steep surfaces keep their confidence", "[shader][ibl][ssr]" )
{
    using namespace IBLCompositionFixture;

    SECTION( "The surface step is the smaller change on each axis" )
    {
        CHECK( getSSRSurfaceStep( 10.f, float4{ 9.8f, 10.2f, 9.9f, 10.1f } ) == Catch::Approx( 0.3f ) );
        CHECK( getSSRSurfaceStep( 10.f, float4{ 9.8f, 50.f, 9.9f, 10.1f } ) == Catch::Approx( 0.3f ) );
        CHECK( getSSRSurfaceStep( 10.f, float4{ 10.f, 10.f, 10.f, 10.f } ) == 0.f );
    }
    SECTION( "A feature one texel wide is not a slope" )
    {
        CHECK( getSSRSurfaceStep( 10.f, float4{ 30.f, 30.f, 10.f, 10.f } ) == 0.f );
        CHECK( getSSRSurfaceStep( 10.f, float4{ 1000.f, 1000.f, 9.9f, 10.1f } ) == Catch::Approx( 0.1f ) );
        CHECK( getSSRSurfaceStep( 10.f, float4{ 9.8f, 9.8f, 9.9f, 10.1f } ) == Catch::Approx( 0.1f ) );
    }
    SECTION( "A ray inside the staircase of a steep surface is a full hit" )
    {
        CHECK( getSSRHitConfidence( 0.3f, 0.01f, 0.6f, 0.03f, 1.5f ) == 1.f );
        CHECK( getSSRHitConfidence( 0.6f, 0.01f, 0.6f, 0.03f, 1.5f ) == 1.f );
        CHECK( getSSRHitConfidence( 0.3f, 0.01f, 0.f, 0.03f, 1.5f ) == 0.f );
    }
    SECTION( "Where the bracket ends within the texel does not change the confidence" )
    {
        for ( const F32 behind : { 0.f, 0.01f, 0.02f, 0.03f, 0.039f } )
        {
            CHECK( getSSRHitConfidence( behind, 0.01f, 0.f, 0.03f, 1.5f ) == 1.f );
        }
    }
    SECTION( "A ray far behind the surface still passes behind it" )
    {
        CHECK( getSSRHitConfidence( 1.f, 0.01f, 0.3f, 0.03f, 1.5f ) == 0.f );
        CHECK( getSSRHitConfidence( 1.5f, 0.01f, 100.f, 0.03f, 1.5f ) == 0.f );
        CHECK( getSSRHitConfidence( 0.7f, 0.01f, 100.f, 0.03f, 1.5f ) == 1.f );
        const F32 partial = getSSRHitConfidence( 0.465f, 0.01f, 0.3f, 0.03f, 1.5f );
        CHECK( partial > 0.f );
        CHECK( partial < 1.f );
    }
    SECTION( "A gentle surface keeps the minimum allowance" )
    {
        CHECK( getSSRHitConfidence( 0.029f, 0.f, 0.f, 0.03f, 1.5f ) == 1.f );
        CHECK( getSSRHitConfidence( 0.061f, 0.f, 0.f, 0.03f, 1.5f ) == 0.f );
    }
    SECTION( "Surfaces without thickness are never hit" )
    {
        CHECK( getSSRHitConfidence( 0.f, 0.01f, 0.3f, 0.03f, 0.f ) == 0.f );
    }
    SECTION( "A neighbour at the centre's distance adds no step beside a silhouette" )
    {
        CHECK( getSSRSurfaceStep( 10.f, float4{ 10.f, 20.f, 10.f, 10.f } ) == 0.f );
    }
}

TEST_CASE( "Shader recompile requests queue each program once and replace its pending retry", "[shader]" )
{
    auto& queued = Attorney::ShaderProgramTestAccess::RecompileQueue();
    auto& failed = Attorney::ShaderProgramTestAccess::FailedRecompileQueue();
    const auto previousQueued = queued;
    const auto previousFailed = failed;
    SCOPE_EXIT
    {
        queued = previousQueued;
        failed = previousFailed;
    };
    queued.clear();
    failed.clear();

    // The queue only compares program addresses, so placeholder storage stands in for real programs
    std::array<std::byte, 2u> placeholders{};
    ShaderProgram* const first = reinterpret_cast<ShaderProgram*>( &placeholders[0] );
    ShaderProgram* const second = reinterpret_cast<ShaderProgram*>( &placeholders[1] );

    Attorney::ShaderProgramTestAccess::QueueRecompile( first );
    Attorney::ShaderProgramTestAccess::QueueRecompile( first );
    REQUIRE( queued.size() == 1u );
    CHECK( queued[0]._program == first );

    failed.push_back( { ._program = second, ._queueDelay = 5u, ._queueDelayHighWaterMark = 5u } );
    Attorney::ShaderProgramTestAccess::QueueRecompile( second );
    CHECK( failed.empty() );
    REQUIRE( queued.size() == 2u );
    CHECK( queued[1]._program == second );
    CHECK( queued[1]._queueDelay == 0u );
}

TEST_CASE( "Unregistering a shader program drops its queued recompile and pending retry", "[shader]" )
{
    auto& queued = Attorney::ShaderProgramTestAccess::RecompileQueue();
    auto& failed = Attorney::ShaderProgramTestAccess::FailedRecompileQueue();
    const auto previousQueued = queued;
    const auto previousFailed = failed;
    SCOPE_EXIT
    {
        queued = previousQueued;
        failed = previousFailed;
    };
    queued.clear();
    failed.clear();

    std::array<std::byte, 2u> placeholders{};
    ShaderProgram* const removed = reinterpret_cast<ShaderProgram*>( &placeholders[0] );
    ShaderProgram* const kept = reinterpret_cast<ShaderProgram*>( &placeholders[1] );

    Attorney::ShaderProgramTestAccess::QueueRecompile( removed );
    Attorney::ShaderProgramTestAccess::QueueRecompile( kept );
    failed.push_back( { ._program = removed, ._queueDelay = 5u, ._queueDelayHighWaterMark = 5u } );
    failed.push_back( { ._program = kept, ._queueDelay = 5u, ._queueDelayHighWaterMark = 5u } );

    Attorney::ShaderProgramTestAccess::DropQueuedRecompiles( removed );

    REQUIRE( queued.size() == 1u );
    CHECK( queued[0]._program == kept );
    REQUIRE( failed.size() == 1u );
    CHECK( failed[0]._program == kept );
}

TEST_CASE( "Rebuilding all shaders skips the slots of unregistered programs", "[shader]" )
{
    auto& queued = Attorney::ShaderProgramTestAccess::RecompileQueue();
    auto& failed = Attorney::ShaderProgramTestAccess::FailedRecompileQueue();
    auto& programs = Attorney::ShaderProgramTestAccess::Programs();
    const auto previousQueued = queued;
    const auto previousFailed = failed;
    const vector<ShaderProgram*> previousPrograms( programs.begin(), programs.end() );
    SCOPE_EXIT
    {
        queued = previousQueued;
        failed = previousFailed;
        programs.assign( previousPrograms.begin(), previousPrograms.end() );
    };
    queued.clear();
    failed.clear();
    programs.clear();

    std::array<std::byte, 1u> placeholder{};
    ShaderProgram* const live = reinterpret_cast<ShaderProgram*>( &placeholder[0] );
    programs.push_back( nullptr );
    programs.push_back( live );
    programs.push_back( nullptr );

    Attorney::ShaderProgramTestAccess::RebuildAllShaders();

    REQUIRE( queued.size() == 1u );
    CHECK( queued[0]._program == live );
}

TEST_CASE( "Shader recompiles skip programs that are no longer registered", "[shader]" )
{
    auto& programs = Attorney::ShaderProgramTestAccess::Programs();
    const vector<ShaderProgram*> previousPrograms( programs.begin(), programs.end() );
    SCOPE_EXIT
    {
        programs.assign( previousPrograms.begin(), previousPrograms.end() );
    };
    programs.clear();
    programs.push_back( nullptr );

    // Never dereferenced: an unregistered program may already be freed
    std::array<std::byte, 1u> placeholder{};
    const ShaderProgram* const unloaded = reinterpret_cast<const ShaderProgram*>( &placeholder[0] );
    CHECK( Attorney::ShaderProgramTestAccess::RetainRegisteredProgram( unloaded ) == INVALID_HANDLE<ShaderProgram> );
}

namespace
{
    class CountedShaderModule final : public ShaderModule
    {
      public:
        CountedShaderModule( GFXDevice& context, const std::string_view name, U32& liveCount )
            : ShaderModule( context, name )
            , _liveCount( liveCount )
        {
            ++_liveCount;
        }

        ~CountedShaderModule() override
        {
            --_liveCount;
        }

        static ShaderModule* Store( GFXDevice& context, const std::string_view name, U32& liveCount )
        {
            LockGuard<SharedMutex> lock( s_shaderNameLock );
            return StoreLocked( _ID( name ), std::make_unique<CountedShaderModule>( context, name, liveCount ) );
        }

      private:
        U32& _liveCount;
    };
}

TEST_CASE( "A replaced shader module stays alive until the last program using it lets go", "[shader]" )
{
    platformInitRunListener::PlatformInit();
    const platformInitRunListener::LocalizationScope localization{};
    Application app;
    Kernel kernel{ EngineCommandLine{}, app };
    PlatformContext& context = kernel.platformContext();
    U32 liveCount = 0u;
    SCOPE_EXIT
    {
        ShaderModule::DestroyStaticData();
        Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
        context.terminate();
    };

    constexpr std::string_view NAME = "replaced-shader-module-test";
    noShaderProgram reloaded{ context, ResourceDescriptor<ShaderProgram>{ "reloaded" } };
    noShaderProgram untouched{ context, ResourceDescriptor<ShaderProgram>{ "untouched" } };

    ShaderModule* const oldModule = CountedShaderModule::Store( context.gfx(), NAME, liveCount );
    oldModule->registerParent( &reloaded );
    oldModule->registerParent( &untouched );

    ShaderModule* const newModule = CountedShaderModule::Store( context.gfx(), NAME, liveCount );
    newModule->registerParent( &reloaded );
    REQUIRE( liveCount == 2u );
    CHECK( newModule->generation() == oldModule->generation() + 1u );

    oldModule->deregisterParent( &reloaded );
    ShaderModule::Idle( false );
    REQUIRE( liveCount == 2u );

    oldModule->deregisterParent( &untouched );
    ShaderModule::Idle( false );
    CHECK( liveCount == 1u );
    CHECK( ShaderModule::GetShader( NAME ) == newModule );
}

TEST_CASE( "Only the indirect term carries ambient occlusion: direct light, emission and fog are not dimmed", "[shader][ssao]" )
{
    using namespace SSAOCompositionFixture;
    indirect = float3{ 2.f, 4.f, 8.f };
    direct = float3{ 4.f, 2.f, 3.f };
    dvd_CameraPosition = float3{ 0.f };
    dvd_fogDetails = {};
    VAR._vertexW = float4{ 0.f, 10.f, 0.f, 1.f };
    const PBRMaterial material{ float3{ 1.f, 5.f, 7.f }, 0.25f };

    const auto pixel = [&]()
    {
        return getPixelColour( float4{ 0.f, 0.f, 0.f, 0.65f }, {}, float3{ 0.f, 1.f, 0.f }, material,
                               float3{ 0.f, 1.f, 0.f }, {}, float4{ 0.f }, float4{ 0.f } );
    };
    const auto checkPixel = []( const float4& actual, const float3& expected )
    {
        CHECK( actual.r == Catch::Approx( expected.r ) );
        CHECK( actual.g == Catch::Approx( expected.g ) );
        CHECK( actual.b == Catch::Approx( expected.b ) );
        CHECK( actual.a == Catch::Approx( 0.65f ) );
    };

    SECTION( "Ambient visibility preserves direct and emissive radiance" )
    {
        for ( const F32 amount : { 0.f, 0.25f, 1.f } )
        {
            visibility = amount;
            checkPixel( pixel(), indirect * amount + direct + material._emissive );
        }
    }
    SECTION( "A highlight too bright for the half-float screen target is capped per channel" )
    {
        constexpr F32 largestFiniteHalfFloat = 65504.f;

        visibility = 0.f;
        direct = float3{ 1e6f, 2.f, 3.f };
        const float4 lit = pixel();
        CHECK( lit.r < largestFiniteHalfFloat );
        checkPixel( lit, float3{ MAX_LIT_RADIANCE, 2.f + material._emissive.g, 3.f + material._emissive.b } );
    }
    SECTION( "Fog colour is applied after lighting rather than occluded" )
    {
        visibility = 0.f;
        dvd_fogDetails._colourAndDensity = float4{ 3.f, 2.f, 1.f, 0.1f };
        dvd_fogDetails._colourSunScatter.a = 0.8f;
        const F32 fogAmount = 0.8f * ( 1.f - std::exp( -1.f ) );
        checkPixel( pixel(), mix( direct + material._emissive, dvd_fogDetails._colourAndDensity.rgb, fogAmount ) );
    }
    SECTION( "The fog adds the sunlight it scatters behind the volumetric march" )
    {
        visibility = 0.f;
        dvd_fogDetails._colourAndDensity = float4{ 3.f, 2.f, 1.f, 0.1f };
        dvd_fogDetails._colourSunScatter = float4{ 8.f, 4.f, 2.f, 0.8f };
        const auto fogTo = []( const F32 height ) { return 0.8f * ( 1.f - std::exp( -0.1f * height ) ); };
        const float3 fogged = mix( direct + material._emissive, dvd_fogDetails._colourAndDensity.rgb, fogTo( 10.f ) );

        dvd_HazeGlowStart = 4.f;
        const F32 scattered = std::exp( -fogTo( 4.f ) ) - std::exp( -fogTo( 10.f ) );
        checkPixel( pixel(), fogged + float3{ 8.f, 4.f, 2.f } * ( 0.5f * scattered ) );

        dvd_HazeGlowStart = 10.f;
        checkPixel( pixel(), fogged );
        dvd_HazeGlowStart = 0.f;
    }
    SECTION( "Fog stays finite when its exponentials would overflow" )
    {
        visibility = 0.f;
        dvd_fogDetails._colourAndDensity = float4{ 3.f, 2.f, 1.f, 0.25f };

        dvd_fogDetails._colourSunScatter.a = 0.f;
        VAR._vertexW = float4{ 0.f, -356.f, 0.f, 1.f };
        checkPixel( pixel(), direct + material._emissive );

        dvd_fogDetails._colourSunScatter.a = 0.25f;
        dvd_CameraPosition = float3{ 0.f, -400.f, 0.f };
        VAR._vertexW = float4{ 0.f, -420.f, 0.f, 1.f };
        checkPixel( pixel(), dvd_fogDetails._colourAndDensity.rgb );
    }
}

TEST_CASE( "OpenGL buffer bindings are unique per namespace across shader stages", "[shader][descriptor][render_smoke]" )
{
    CHECK( Attorney::ShaderProgramTestAccess::IsStorageBindingWithinLimit( RenderAPI::OpenGL, 15u, 16u ) );
    CHECK_FALSE( Attorney::ShaderProgramTestAccess::IsStorageBindingWithinLimit( RenderAPI::OpenGL, 16u, 16u ) );
    CHECK( Attorney::ShaderProgramTestAccess::IsStorageBindingWithinLimit( RenderAPI::Vulkan, 15u, 4u ) );

    const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
    const auto oldSlots = Attorney::ShaderProgramTestAccess::BindingSlots();
    SCOPE_EXIT
    {
        Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        Attorney::ShaderProgramTestAccess::BindingSlots() = oldSlots;
    };

    Attorney::ShaderProgramTestAccess::Bindings() = {};
    Attorney::ShaderProgramTestAccess::BindingSlots() = {};
    for ( U8 slot = 0u; slot < 16u; ++slot )
    {
        if ( slot < 6u )
        {
            Attorney::ShaderProgramTestAccess::RegisterSetLayoutBinding( DescriptorSetUsage::PER_DRAW, slot,
                                                                         DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC,
                                                                         ShaderStageVisibility::ALL );
            CHECK( ShaderProgram::GetGLBindingForDescriptorSlot( DescriptorSetUsage::PER_DRAW, slot ) == slot );
        }

        const auto visibility = slot % 2u == 0u ? ShaderStageVisibility::COMPUTE : ShaderStageVisibility::FRAGMENT;
        const auto type = slot % 2u == 0u ? DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC :
                                          DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC;
        Attorney::ShaderProgramTestAccess::RegisterSetLayoutBinding( DescriptorSetUsage::PER_BATCH, slot, type, visibility );
        CHECK( ShaderProgram::GetGLBindingForDescriptorSlot( DescriptorSetUsage::PER_BATCH, slot ) == slot );

        const auto [storageUsage, storageSlot] = ShaderProgram::GetDescriptorSlotForGLBinding(
            slot, DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC );
        CHECK( storageUsage == DescriptorSetUsage::PER_BATCH );
        CHECK( storageSlot == slot );
        if ( slot < 6u )
        {
            const auto [uniformUsage, uniformSlot] = ShaderProgram::GetDescriptorSlotForGLBinding(
                slot, DescriptorSetBindingType::UNIFORM_BUFFER_STATIC );
            CHECK( uniformUsage == DescriptorSetUsage::PER_DRAW );
            CHECK( uniformSlot == slot );
        }
    }
}

TEST_CASE( "Every named descriptor slot is registered and no unnamed slot is", "[shader][descriptor]" )
{
    const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
    const auto oldSlots = Attorney::ShaderProgramTestAccess::BindingSlots();
    SCOPE_EXIT
    {
        Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        Attorney::ShaderProgramTestAccess::BindingSlots() = oldSlots;
    };

    Attorney::ShaderProgramTestAccess::Bindings() = {};
    Attorney::ShaderProgramTestAccess::BindingSlots() = {};
    // Registering a slot twice asserts inside RegisterSetLayoutBinding.
    GFXDevice::RegisterDescriptorSetLayouts();

    const auto checkSet = []( const DescriptorSetUsage usage, const std::span<const char* const> slotNames )
    {
        const auto& bindings = Attorney::ShaderProgramTestAccess::Bindings()[to_base( usage )];
        for ( U8 slot = 0u; slot < MAX_BINDINGS_PER_DESCRIPTOR_SET; ++slot )
        {
            const bool named = slot < slotNames.size();
            CAPTURE( TypeUtil::DescriptorSetUsageToString( usage ), slot, named ? slotNames[slot] : "unnamed" );
            CHECK( (bindings[slot]._type != DescriptorSetBindingType::COUNT) == named );
        }
    };
    checkSet( DescriptorSetUsage::PER_FRAME, Names::perFrameSlot );
    checkSet( DescriptorSetUsage::PER_PASS,  Names::perPassSlot );
    checkSet( DescriptorSetUsage::PER_BATCH, Names::perBatchSlot );
    checkSet( DescriptorSetUsage::PER_DRAW,  Names::perDrawSlot );
}

TEST_CASE( "Shader compilation uses the selected backend's SPIR-V environment", "[shader]" )
{
    const ShaderCompilerLifetime compilerLifetime{};
    constexpr char openGLShader[] = R"(
        #version 460
        layout(location = 0) in vec3 position;
        layout(std140, binding = 1) uniform DrawData { mat4 transform; };
        void main() { gl_Position = transform * vec4(position, 1.f); }
    )";
    constexpr char vulkanShader[] = R"(
        #version 460
        layout(location = 0) in vec3 position;
        layout(std140, set = 1, binding = 1) uniform DrawData { mat4 transform; };
        layout(push_constant) uniform PushData { vec4 offset; } pushData;
        void main() { gl_Position = transform * vec4(position, 1.f) + pushData.offset; }
    )";

    std::vector<unsigned int> spirv;
    REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::VERTEX, openGLShader, spirv, RenderAPI::OpenGL ) );
    REQUIRE( spirv.size() >= 5 );
    CHECK( spirv[0] == 0x07230203u );
    CHECK( spirv[1] == 0x00010000u );

    spirv.clear();
    REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::VERTEX, vulkanShader, spirv, RenderAPI::Vulkan ) );
    REQUIRE( spirv.size() >= 5 );
    CHECK( spirv[0] == 0x07230203u );
    CHECK( spirv[1] == 0x00010600u );
}

TEST_CASE( "Concurrent compiles match serial compiles so startup programs can load in parallel", "[shader][startup]" )
{
    const ShaderCompilerLifetime compilerLifetime{};

    constexpr size_t sourceCount = 8u;
    std::array<string, sourceCount> sources;
    for ( size_t i = 0u; i < sourceCount; ++i )
    {
        sources[i] = Util::StringFormat( R"(
            #version 460
            layout(location = 0) out vec4 colour;
            layout(location = 0) in vec2 uv;
            void main()
            {{
                float value = 0.f;
                for ( int i = 0; i < {}; ++i )
                {{
                    value += sin( uv.x * float( i ) ) * cos( uv.y * float( i ) );
                }}
                colour = vec4( value );
            }}
        )", 4 + to_I32( i ) );
    }

    std::array<std::vector<unsigned int>, sourceCount> serial;
    for ( size_t i = 0u; i < sourceCount; ++i )
    {
        REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, sources[i].c_str(), serial[i], RenderAPI::Vulkan ) );
    }

    std::array<std::vector<unsigned int>, sourceCount> concurrent;
    std::array<std::atomic_bool, sourceCount> succeeded{};
    {
        std::vector<std::thread> workers;
        for ( size_t i = 0u; i < sourceCount; ++i )
        {
            workers.emplace_back( [&, i]()
            {
                succeeded[i].store( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, sources[i].c_str(), concurrent[i], RenderAPI::Vulkan ) );
            } );
        }
        for ( std::thread& worker : workers )
        {
            worker.join();
        }
    }

    for ( size_t i = 0u; i < sourceCount; ++i )
    {
        REQUIRE( succeeded[i].load() );
        CHECK( concurrent[i] == serial[i] );
    }
}

TEST_CASE( "SPIR-V draw-index detection inspects compiled shader modules", "[shader][indirect_batch]" )
{
    const ShaderCompilerLifetime compilerLifetime{};
    constexpr char withoutDrawIndex[] = R"(
        #version 460
        layout(location = 0) in vec3 position;
        void main() { gl_Position = vec4(position, 1.f); }
    )";
    constexpr char withDrawIndex[] = R"(
        #version 460
        layout(location = 0) in vec3 position;
        void main() { gl_Position = vec4(position + vec3(float(gl_DrawID)), 1.f); }
    )";

    std::vector<unsigned int> ordinary;
    std::vector<unsigned int> drawIndex;
    REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::VERTEX, withoutDrawIndex, ordinary, RenderAPI::Vulkan ) );
    REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::VERTEX, withDrawIndex, drawIndex, RenderAPI::Vulkan ) );

    bool usesDrawIndex = true;
    REQUIRE( SpirvHelper::UsesDrawIndex( ordinary, usesDrawIndex ) );
    CHECK_FALSE( usesDrawIndex );
    REQUIRE( SpirvHelper::UsesDrawIndex( drawIndex, usesDrawIndex ) );
    CHECK( usesDrawIndex );

    SECTION( "member and decoration-group forms are conservative" )
    {
        auto member = ordinary;
        member.insert( member.end(), { ( 5u << 16u ) | SpvOpMemberDecorate, 1u, 0u,
                                       SpvDecorationBuiltIn, SpvBuiltInDrawIndex } );
        REQUIRE( SpirvHelper::UsesDrawIndex( member, usesDrawIndex ) );
        CHECK( usesDrawIndex );

        auto group = ordinary;
        group.insert( group.end(), { ( 4u << 16u ) | SpvOpDecorate, 1u,
                                     SpvDecorationBuiltIn, SpvBuiltInDrawIndex } );
        REQUIRE( SpirvHelper::UsesDrawIndex( group, usesDrawIndex ) );
        CHECK( usesDrawIndex );
    }
    SECTION( "alternative built-in decoration forms cannot enable batching" )
    {
        for ( const auto opcode : { SpvOpDecorateId, SpvOpDecorateString } )
        {
            auto alternative = ordinary;
            alternative.insert( alternative.end(), { ( 4u << 16u ) | opcode, 1u,
                                                     SpvDecorationBuiltIn, 0u } );
            REQUIRE( SpirvHelper::UsesDrawIndex( alternative, usesDrawIndex ) );
            CHECK( usesDrawIndex );
        }

        auto member = ordinary;
        member.insert( member.end(), { ( 5u << 16u ) | SpvOpMemberDecorateString, 1u, 0u,
                                       SpvDecorationBuiltIn, 0u } );
        REQUIRE( SpirvHelper::UsesDrawIndex( member, usesDrawIndex ) );
        CHECK( usesDrawIndex );
    }
    SECTION( "truncated and malformed instruction streams are rejected" )
    {
        auto broken = ordinary;
        broken.resize( 4u );
        CHECK_FALSE( SpirvHelper::UsesDrawIndex( broken, usesDrawIndex ) );

        broken = ordinary;
        broken[0] = 0u;
        CHECK_FALSE( SpirvHelper::UsesDrawIndex( broken, usesDrawIndex ) );

        broken = ordinary;
        broken.push_back( SpvOpNop );
        CHECK_FALSE( SpirvHelper::UsesDrawIndex( broken, usesDrawIndex ) );

        broken = ordinary;
        broken.push_back( ( 4u << 16u ) | SpvOpDecorate );
        CHECK_FALSE( SpirvHelper::UsesDrawIndex( broken, usesDrawIndex ) );

        broken = ordinary;
        broken.insert( broken.end(), { ( 3u << 16u ) | SpvOpDecorate, 1u, SpvDecorationBuiltIn } );
        CHECK_FALSE( SpirvHelper::UsesDrawIndex( broken, usesDrawIndex ) );

        broken = ordinary;
        broken.insert( broken.end(), { ( 3u << 16u ) | SpvOpDecorateId, 1u, SpvDecorationBuiltIn } );
        CHECK_FALSE( SpirvHelper::UsesDrawIndex( broken, usesDrawIndex ) );
    }
}

TEST_CASE( "Shader thread preprocessing survives repeated initialization", "[shader][render_smoke]" )
{
    const NonInteractiveAssertions nonInteractive{};
    REQUIRE( nonInteractive._ready );
    platformInitRunListener::PlatformInit();
    const platformInitRunListener::LocalizationScope localization{};
    const ConsoleScope console{};
    REQUIRE( glswGetCurrentContext() == nullptr );
    SCOPE_EXIT
    {
        if ( glswGetCurrentContext() != nullptr )
        {
            glswShutdown();
        }
        Attorney::ShaderProgramTestAccess::ClearAtoms();
    };

    Attorney::ShaderProgramTestAccess::InitAtomLocations();
    Configuration config{};
    const string shaderPath = Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator;
    for ( U8 iteration = 0u; iteration < 6u; ++iteration )
    {
        CAPTURE( iteration );
        REQUIRE( Attorney::ShaderProgramTestAccess::InitThread( RenderAPI::Vulkan, config ) );
        REQUIRE( glswSetPath( shaderPath.c_str(), ".glsl" ) == 1 );
        ShaderProgram::LoadData data{};
        data._type = ShaderType::VERTEX;
        data._sourceFile = "baseVertexShaders.glsl";
        data._sourceName = "baseVertexShaders.Vertex.FullScreenQuad";
        data._shaderName = data._sourceName;
        eastl::vector_set<U64> atoms;
        Attorney::ShaderProgramTestAccess::Parse( RenderAPI::Vulkan, {}, data, atoms );
        REQUIRE_FALSE( data._sourceCodeGLSL.empty() );
        CHECK( data._sourceCodeGLSL.find( "gl_Position" ) != string::npos );
        REQUIRE( glswShutdown() == 1 );
    }
}

TEST_CASE( "Shader diagnostics accept full-length source text", "[shader][render_smoke]" )
{
    const NonInteractiveAssertions nonInteractive{};
    REQUIRE( nonInteractive._ready );
    platformInitRunListener::PlatformInit();
    const ShaderCompilerLifetime compilerLifetime{};
    const ConsoleScope console{};
    Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, true );

    const std::string invalidShader = "#version 460\n/* 100% diagnostic " + std::string( 5000u, 'x' ) +
                                      "*/\nvoid main() { invalid_shader_token; }\n";
    bool capturedSource = false;
    size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
    {
        capturedSource |= std::string_view{ entry._text }.find( invalidShader ) != std::string_view::npos;
    } );
    SCOPE_EXIT
    {
        [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
        CHECK( unbound );
    };

    std::vector<unsigned int> spirv;
    CHECK_FALSE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, invalidShader.c_str(), spirv, RenderAPI::Vulkan ) );
    CHECK( capturedSource );
}

TEST_CASE( "Shader includes expand nested atoms, reload edited atoms and reject invalid, cyclic and too-deep chains", "[shader][includes]" )
{
    const NonInteractiveAssertions nonInteractive{};
    REQUIRE( nonInteractive._ready );
    platformInitRunListener::PlatformInit();
    const platformInitRunListener::LocalizationScope localization{};
    const ConsoleScope console{};
    string diagnostics;
    size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
    {
        if ( entry._type == Console::EntryType::ERR )
        {
            diagnostics.append( entry._text );
        }
    } );
    SCOPE_EXIT
    {
        [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
        CHECK( unbound );
    };

    SCOPE_EXIT
    {
        Attorney::ShaderProgramTestAccess::ClearAtoms();
    };
    Attorney::ShaderProgramTestAccess::InitAtomLocations();

    const std::array validIncludes{
        "#include \"terrainUtils.cmn\"   \t",
        "  # include \"terrainUtils.cmn\" // terrain settings",
        "#include <terrainUtils.cmn> /* terrain settings */   "
    };
    for ( const char* include : validIncludes )
    {
        INFO( include );
        string source = include;
        eastl::vector_set<U64> atoms;
        Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
        CHECK( source.find( "#define USE_CUSTOM_TEXTURE_OMR" ) != string::npos );
        CHECK( atoms.contains( _ID( "terrainUtils.cmn" ) ) );
        CHECK( atoms.contains( _ID( "nodeBufferedInput.cmn" ) ) );
    }

    const std::array invalidIncludes{
        "#include \"terrainUtils.cmn\" extra",
        "#include \"terrainUtils.cmn\" /* comment */ extra */",
        "#include \"terrainUtils.cmn>",
        "#include \" \"",
        "#include \"terrainUtils.bad\"",
        "#include \"missing-shader-test-atom.cmn\""
    };
    for ( const char* include : invalidIncludes )
    {
        INFO( include );
        string source = include;
        eastl::vector_set<U64> atoms;
        Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
        CHECK( source.empty() );
    }

    {
        string source = "#include \"terrainUtils.cmn\"\n#include \"missing-shader-test-atom.cmn\"";
        eastl::vector_set<U64> atoms;
        Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
        CHECK( source.empty() );
        CHECK( atoms.contains( _ID( "terrainUtils.cmn" ) ) );
        CHECK( atoms.contains( _ID( "nodeBufferedInput.cmn" ) ) );
        CHECK( atoms.contains( _ID( "missing-shader-test-atom.cmn" ) ) );
    }

    const ScopedTempDirectory tempDir{ "divide-shader-includes-" };
    const ResourcePath oldLocation = Attorney::ShaderProgramTestAccess::CommonAtomLocation();
    SCOPE_EXIT
    {
        Attorney::ShaderProgramTestAccess::CommonAtomLocation() = oldLocation;
        Attorney::ShaderProgramTestAccess::ClearAtoms();
    };
    Attorney::ShaderProgramTestAccess::CommonAtomLocation() = tempDir._path;

    const auto writeAtom = [&tempDir]( const std::string_view name, const std::string_view text )
    {
        return writeFile( tempDir._path, name, text.data(), text.size(), FileType::TEXT ) == FileError::NONE;
    };
    REQUIRE( writeAtom( "parent.cmn", "#include \"child.cmn\"\n" ) );

    string source = "#include \"parent.cmn\"";
    eastl::vector_set<U64> atoms;
    diagnostics.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.empty() );
    CHECK( diagnostics.find( "cannot open include file" ) != string::npos );

    REQUIRE( writeAtom( "child.cmn", "const float nestedAtomFixture = 1.f;\n" ) );
    source = "#include \"parent.cmn\"";
    atoms.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.find( "nestedAtomFixture" ) != string::npos );
    CHECK( atoms.contains( _ID( "parent.cmn" ) ) );
    CHECK( atoms.contains( _ID( "child.cmn" ) ) );

    REQUIRE( writeAtom( "wrapper.cmn", "#include \"parent.cmn\"\n" ) );
    source = "#include \"wrapper.cmn\"";
    atoms.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.find( "nestedAtomFixture" ) != string::npos );
    CHECK( atoms.contains( _ID( "wrapper.cmn" ) ) );
    CHECK( atoms.contains( _ID( "parent.cmn" ) ) );
    CHECK( atoms.contains( _ID( "child.cmn" ) ) );

    REQUIRE( writeAtom( "child.cmn", "const float updatedNestedAtomFixture = 2.f;\n" ) );
    Attorney::ShaderProgramTestAccess::EraseAtom( _ID( "child.cmn" ) );
    source = "#include \"wrapper.cmn\"";
    atoms.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.find( "updatedNestedAtomFixture" ) != string::npos );
    CHECK( atoms.contains( _ID( "wrapper.cmn" ) ) );
    CHECK( atoms.contains( _ID( "parent.cmn" ) ) );
    CHECK( atoms.contains( _ID( "child.cmn" ) ) );

    Attorney::ShaderProgramTestAccess::ClearAtoms();
    REQUIRE( writeAtom( "child.cmn", "#include \"invalid.cmn\" extra\n" ) );
    source = "#include \"parent.cmn\"";
    diagnostics.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.empty() );
    CHECK( diagnostics.find( "Invalid shader include" ) != string::npos );

    Attorney::ShaderProgramTestAccess::ClearAtoms();
    REQUIRE( writeAtom( "child.cmn", "#include \"parent.cmn\"\n" ) );
    source = "#include \"parent.cmn\"";
    diagnostics.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.empty() );
    CHECK( diagnostics.find( "Cyclic shader include" ) != string::npos );

    Attorney::ShaderProgramTestAccess::ClearAtoms();
    const auto deepAtomName = []( const size_t index )
    {
        return Util::StringFormat( "deep{}.cmn", index );
    };
    for ( size_t i = 0u; i < 63u; ++i )
    {
        REQUIRE( writeAtom( deepAtomName( i ), Util::StringFormat( "#include \"{}\"\n", deepAtomName( i + 1u ) ) ) );
    }
    REQUIRE( writeAtom( deepAtomName( 63u ), "const float deepestAtomFixture = 3.f;\n" ) );
    REQUIRE( writeAtom( deepAtomName( 64u ), "const float tooDeepAtomFixture = 4.f;\n" ) );

    for ( U8 pass = 0u; pass < 2u; ++pass )
    {
        INFO( "pass " << to_U32( pass ) << ( pass == 0u ? " loads the chain from disk" : " reuses the cached atoms" ) );
        source = "#include \"deep0.cmn\"";
        atoms.clear();
        Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
        CHECK( source.find( "deepestAtomFixture" ) != string::npos );
        CHECK( atoms.size() == 64u );
    }

    REQUIRE( writeAtom( "wrapper.cmn", "#include \"deep0.cmn\"\n" ) );
    source = "#include \"wrapper.cmn\"";
    diagnostics.clear();
    atoms.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.empty() );
    CHECK( diagnostics.find( "Header inclusion depth limit reached" ) != string::npos );
    CHECK( atoms.contains( _ID( "wrapper.cmn" ) ) );
    CHECK( atoms.contains( _ID( "deep0.cmn" ) ) );
    CHECK( atoms.contains( _ID( "deep63.cmn" ) ) );

    Attorney::ShaderProgramTestAccess::ClearAtoms();
    REQUIRE( writeAtom( deepAtomName( 63u ), "#include \"deep64.cmn\"\n" ) );
    source = "#include \"deep0.cmn\"";
    diagnostics.clear();
    Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
    CHECK( source.empty() );
    CHECK( diagnostics.find( "Header inclusion depth limit reached" ) != string::npos );
}

    TEST_CASE( "Half-resolution SSAO resampling shaders compile for both rendering backends", "[shader][ssao][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};
        REQUIRE( glswGetCurrentContext() == nullptr );

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
        };

        const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
        SCOPE_EXIT
        {
            if ( glswGetCurrentContext() != nullptr )
            {
                glswShutdown();
            }
            Attorney::ShaderProgramTestAccess::ClearAtoms();
            Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        for ( U8 set = 0u; set < to_base( DescriptorSetUsage::COUNT ); ++set )
        {
            for ( U8 slot = 0u; slot < MAX_BINDINGS_PER_DESCRIPTOR_SET; ++slot )
            {
                Attorney::ShaderProgramTestAccess::Bindings()[set][slot]._glBinding = to_U8( set * MAX_BINDINGS_PER_DESCRIPTOR_SET + slot );
            }
        }

        struct Variant
        {
            const char* _name;
            PerDrawSlot _firstSlot;
            U8 _slotCount;
            bool _halfGeneration = false;
        };
        constexpr std::array variants{
            Variant{ "SSAOPass.Fragment.SSAODownsample", PerDrawSlot::TEX_1, 2u },
            Variant{ "SSAOPass.Fragment.SSAOUpsample", PerDrawSlot::TEX_0, 4u },
            Variant{ "SSAOPass.Fragment.SSAOCalc", PerDrawSlot::TEX_0, 3u, false },
            Variant{ "SSAOPass.Fragment.SSAOCalc", PerDrawSlot::TEX_0, 3u, true }
        };

        Configuration config{};
        bool firstAPI = true;
        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            if ( firstAPI )
            {
                REQUIRE( Attorney::ShaderProgramTestAccess::InitThread( api, config ) );
                firstAPI = false;
            }
            else
            {
                REQUIRE( glswShutdown() == 1 );
                REQUIRE( Attorney::ShaderProgramTestAccess::InitGLSW( api, config ) );
            }
            const string shaderPath = Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator;
            REQUIRE( glswSetPath( shaderPath.c_str(), ".glsl" ) == 1 );

            for ( const Variant& variant : variants )
            {
                CAPTURE( api, variant._name );
                ShaderProgram::LoadData data{};
                data._type = ShaderType::FRAGMENT;
                data._sourceFile = "SSAOPass.glsl";
                data._sourceName = variant._name;
                data._shaderName = data._sourceName;
                eastl::vector_set<U64> atoms{};
                diagnostics.clear();
                ModuleDefines defines{ { "SSAO_SAMPLE_COUNT 8" } };
                if ( variant._halfGeneration )
                {
                    defines.emplace_back( "COMPUTE_HALF_RES" );
                }
                Attorney::ShaderProgramTestAccess::Parse( api, defines, data, atoms );
                INFO( diagnostics.c_str() );
                REQUIRE_FALSE( data._sourceCodeGLSL.empty() );
                CHECK( atoms.contains( _ID( "ssaoResampling.cmn" ) ) );

                std::vector<unsigned int> spirv;
                diagnostics.clear();
                const bool compiled = SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, data._sourceCodeGLSL.c_str(), spirv, api );
                INFO( diagnostics.c_str() );
                REQUIRE( compiled );

                if ( api == RenderAPI::Vulkan )
                {
                    Reflection::Data reflection{};
                    REQUIRE( SpirvHelper::BuildReflectionData( ShaderType::FRAGMENT, spirv, api, reflection ) );
                    CHECK( reflection._fragmentOutputs[0u] );
                    REQUIRE( reflection._images.size() == variant._slotCount );
                    const U8 firstSlot = to_base( variant._firstSlot );
                    for ( U8 slot = firstSlot; slot < firstSlot + variant._slotCount; ++slot )
                    {
                        CHECK( std::ranges::any_of( reflection._images, [slot]( const Reflection::ImageEntry& image )
                        {
                            return image._bindingSet == to_base( DescriptorSetUsage::PER_DRAW ) &&
                                   image._bindingSlot == slot && !image._isMultiSampled;
                        } ) );
                    }
                }
            }
        }
    }

    TEST_CASE( "Volumetric scattering shaders compile for both rendering backends", "[shader][volumetric][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};
        REQUIRE( glswGetCurrentContext() == nullptr );

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
        };

        const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
        SCOPE_EXIT
        {
            if ( glswGetCurrentContext() != nullptr )
            {
                glswShutdown();
            }
            Attorney::ShaderProgramTestAccess::ClearAtoms();
            Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        for ( U8 set = 0u; set < to_base( DescriptorSetUsage::COUNT ); ++set )
        {
            for ( U8 slot = 0u; slot < MAX_BINDINGS_PER_DESCRIPTOR_SET; ++slot )
            {
                Attorney::ShaderProgramTestAccess::Bindings()[set][slot]._glBinding = to_U8( set * MAX_BINDINGS_PER_DESCRIPTOR_SET + slot );
            }
        }

        struct Variant
        {
            const char* _name;
            U8 _perDrawImageCount;
            bool _disableSpots = false;
        };
        constexpr std::array variants{
            Variant{ "volumetricScatter.Fragment.March", 1u },
            Variant{ "volumetricScatter.Fragment.March", 1u, true },
            Variant{ "volumetricScatter.Fragment.Temporal", 2u },
            Variant{ "volumetricScatter.Fragment.Composite", 3u }
        };

        Configuration config{};
        bool firstAPI = true;
        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            if ( firstAPI )
            {
                REQUIRE( Attorney::ShaderProgramTestAccess::InitThread( api, config ) );
                firstAPI = false;
            }
            else
            {
                REQUIRE( glswShutdown() == 1 );
                REQUIRE( Attorney::ShaderProgramTestAccess::InitGLSW( api, config ) );
            }
            const string shaderPath = Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator;
            REQUIRE( glswSetPath( shaderPath.c_str(), ".glsl" ) == 1 );

            for ( const Variant& variant : variants )
            {
                CAPTURE( api, variant._name );
                ShaderProgram::LoadData data{};
                data._type = ShaderType::FRAGMENT;
                data._sourceFile = "volumetricScatter.glsl";
                data._sourceName = variant._name;
                data._shaderName = data._sourceName;
                eastl::vector_set<U64> atoms{};
                diagnostics.clear();
                CAPTURE( variant._disableSpots );
                ModuleDefines defines{};
                const bool march = data._sourceName == "volumetricScatter.Fragment.March";
                if ( march )
                {
                    defines.emplace_back( "DISABLE_SHADOW_MAPPING_POINT" );
                    if ( variant._disableSpots )
                    {
                        defines.emplace_back( "DISABLE_SHADOW_MAPPING_SPOT" );
                    }
                }
                Attorney::ShaderProgramTestAccess::Parse( api, defines, data, atoms );
                INFO( diagnostics.c_str() );
                REQUIRE_FALSE( data._sourceCodeGLSL.empty() );

                std::vector<unsigned int> spirv;
                diagnostics.clear();
                const bool compiled = SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, data._sourceCodeGLSL.c_str(), spirv, api );
                INFO( diagnostics.c_str() );
                REQUIRE( compiled );

                if ( api == RenderAPI::Vulkan )
                {
                    Reflection::Data reflection{};
                    REQUIRE( SpirvHelper::BuildReflectionData( ShaderType::FRAGMENT, spirv, api, reflection ) );
                    CHECK( reflection._fragmentOutputs[0u] );
                    const auto perDrawImages = std::ranges::count_if( reflection._images, []( const Reflection::ImageEntry& image )
                    {
                        return image._bindingSet == to_base( DescriptorSetUsage::PER_DRAW );
                    } );
                    CHECK( perDrawImages == variant._perDrawImageCount );
                    const auto hasShadowMap = [&]( const PerFrameSlot slot )
                    {
                        return std::ranges::any_of( reflection._images, [slot]( const Reflection::ImageEntry& image )
                        {
                            return image._bindingSet == to_base( DescriptorSetUsage::PER_FRAME ) && image._bindingSlot == to_base( slot );
                        } );
                    };
                    CHECK( hasShadowMap( PerFrameSlot::SHADOW_SINGLE ) == (march && !variant._disableSpots) );
                    CHECK( hasShadowMap( PerFrameSlot::SHADOW_LAYERED ) == march );
                    CHECK_FALSE( hasShadowMap( PerFrameSlot::SHADOW_CUBE ) );
                    if ( march )
                    {
                        const auto shadow = std::ranges::find_if( reflection._buffers, []( const Reflection::BufferEntry& buffer )
                        {
                            return buffer._bindingSet == to_base( DescriptorSetUsage::PER_FRAME ) && buffer._bindingSlot == to_base( PerFrameSlot::LIGHT_SHADOW );
                        } );
                        REQUIRE( shadow != reflection._buffers.end() );
                        const auto& fields = shadow->_members;
                        REQUIRE( fields.size() == 7u );
                        const auto& spots = fields[1];
                        REQUIRE( spots._name == "dvd_SpotShadowTransforms" );
                        REQUIRE( spots._members.size() == 6u );
                        CHECK( spots._members[3]._name == "dvd_shadowLightScattering" );
                        CHECK( spots._members[3]._offset == 6u * sizeof(float4) );
                        CHECK( spots._members[4]._name == "dvd_shadowLightDirection" );
                        CHECK( spots._members[4]._offset == 7u * sizeof(float4) );
                        CHECK( spots._members[5]._name == "dvd_shadowLightCone" );
                        CHECK( spots._members[5]._offset == 8u * sizeof(float4) );
                        CHECK( fields[2]._offset - spots._offset == Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS * 9u * sizeof(float4) );
                        CHECK( fields.back()._name == "dvd_ScatteringSpotMask" );
                        CHECK( fields.back()._offset == fields[4]._offset + Config::Lighting::WORLD_AO_LEVEL_COUNT * (sizeof(mat4<F32>) + sizeof(float4)) );
                    }
                }
            }
        }
    }

    TEST_CASE( "Heat haze shaders compile for both rendering backends", "[shader][heat_haze][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};
        REQUIRE( glswGetCurrentContext() == nullptr );

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
        };

        const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
        SCOPE_EXIT
        {
            if ( glswGetCurrentContext() != nullptr )
            {
                glswShutdown();
            }
            Attorney::ShaderProgramTestAccess::ClearAtoms();
            Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        for ( U8 set = 0u; set < to_base( DescriptorSetUsage::COUNT ); ++set )
        {
            for ( U8 slot = 0u; slot < MAX_BINDINGS_PER_DESCRIPTOR_SET; ++slot )
            {
                Attorney::ShaderProgramTestAccess::Bindings()[set][slot]._glBinding = to_U8( set * MAX_BINDINGS_PER_DESCRIPTOR_SET + slot );
            }
        }

        struct Variant
        {
            const char* _sourceFile;
            const char* _name;
            U8 _perDrawImageCount;
            ModuleDefines _defines;
        };
        const std::array variants{
            Variant{ "heatHaze.glsl", "heatHaze.Fragment", 2u, { { Util::StringFormat( "VOLUMES_VEC4_COUNT {}", Config::HeatHaze::MAX_VISIBLE_VOLUMES * HeatHaze::VOLUME_VEC4_COUNT ) } } },
            Variant{ "display.glsl", "display.Fragment.HighlightFill", 0u, {} },
            Variant{ "ImmediateModeEmulation.glsl", "ImmediateModeEmulation.Fragment", 1u, { { "WORLD_PASS" }, { "NO_TEXTURE" }, { "OVERLAY_PASS" } } }
        };

        Configuration config{};
        bool firstAPI = true;
        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            if ( firstAPI )
            {
                REQUIRE( Attorney::ShaderProgramTestAccess::InitThread( api, config ) );
                firstAPI = false;
            }
            else
            {
                REQUIRE( glswShutdown() == 1 );
                REQUIRE( Attorney::ShaderProgramTestAccess::InitGLSW( api, config ) );
            }
            const string shaderPath = Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator;
            REQUIRE( glswSetPath( shaderPath.c_str(), ".glsl" ) == 1 );

            for ( const Variant& variant : variants )
            {
                CAPTURE( api, variant._name );
                ShaderProgram::LoadData data{};
                data._type = ShaderType::FRAGMENT;
                data._sourceFile = variant._sourceFile;
                data._sourceName = variant._name;
                data._shaderName = data._sourceName;
                eastl::vector_set<U64> atoms{};
                diagnostics.clear();
                ModuleDefines defines = variant._defines;
                Attorney::ShaderProgramTestAccess::Parse( api, defines, data, atoms );
                INFO( diagnostics.c_str() );
                REQUIRE_FALSE( data._sourceCodeGLSL.empty() );

                std::vector<unsigned int> spirv;
                diagnostics.clear();
                const bool compiled = SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, data._sourceCodeGLSL.c_str(), spirv, api );
                INFO( diagnostics.c_str() );
                REQUIRE( compiled );

                if ( api == RenderAPI::Vulkan )
                {
                    Reflection::Data reflection{};
                    REQUIRE( SpirvHelper::BuildReflectionData( ShaderType::FRAGMENT, spirv, api, reflection ) );
                    CHECK( reflection._fragmentOutputs[0u] );
                    const auto perDrawImages = std::ranges::count_if( reflection._images, []( const Reflection::ImageEntry& image )
                    {
                        return image._bindingSet == to_base( DescriptorSetUsage::PER_DRAW );
                    } );
                    CHECK( perDrawImages == variant._perDrawImageCount );
                }
            }
        }
    }

    TEST_CASE( "Screen-space reflection shader compiles for both rendering backends", "[shader][ssr][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};
        REQUIRE( glswGetCurrentContext() == nullptr );

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
        };

        const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
        SCOPE_EXIT
        {
            if ( glswGetCurrentContext() != nullptr )
            {
                glswShutdown();
            }
            Attorney::ShaderProgramTestAccess::ClearAtoms();
            Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        for ( U8 set = 0u; set < to_base( DescriptorSetUsage::COUNT ); ++set )
        {
            for ( U8 slot = 0u; slot < MAX_BINDINGS_PER_DESCRIPTOR_SET; ++slot )
            {
                Attorney::ShaderProgramTestAccess::Bindings()[set][slot]._glBinding = to_U8( set * MAX_BINDINGS_PER_DESCRIPTOR_SET + slot );
            }
        }

        // Screen colour, depth, normals and previous-frame depth.
        constexpr size_t PerDrawImageCount = 4u;

        Configuration config{};
        bool firstAPI = true;
        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            if ( firstAPI )
            {
                REQUIRE( Attorney::ShaderProgramTestAccess::InitThread( api, config ) );
                firstAPI = false;
            }
            else
            {
                REQUIRE( glswShutdown() == 1 );
                REQUIRE( Attorney::ShaderProgramTestAccess::InitGLSW( api, config ) );
            }
            const string shaderPath = Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator;
            REQUIRE( glswSetPath( shaderPath.c_str(), ".glsl" ) == 1 );

            CAPTURE( api );
            ShaderProgram::LoadData data{};
            data._type = ShaderType::FRAGMENT;
            data._sourceFile = "ScreenSpaceReflections.glsl";
            data._sourceName = "ScreenSpaceReflections.Fragment";
            data._shaderName = data._sourceName;
            eastl::vector_set<U64> atoms{};
            diagnostics.clear();
            Attorney::ShaderProgramTestAccess::Parse( api, {}, data, atoms );
            INFO( diagnostics.c_str() );
            REQUIRE_FALSE( data._sourceCodeGLSL.empty() );

            std::vector<unsigned int> spirv;
            diagnostics.clear();
            const bool compiled = SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, data._sourceCodeGLSL.c_str(), spirv, api );
            INFO( diagnostics.c_str() );
            REQUIRE( compiled );

            if ( api == RenderAPI::Vulkan )
            {
                Reflection::Data reflection{};
                REQUIRE( SpirvHelper::BuildReflectionData( ShaderType::FRAGMENT, spirv, api, reflection ) );
                CHECK( reflection._fragmentOutputs[0u] );
                const auto perDrawImages = std::ranges::count_if( reflection._images, []( const Reflection::ImageEntry& image )
                {
                    return image._bindingSet == to_base( DescriptorSetUsage::PER_DRAW );
                } );
                CHECK( to_size( perDrawImages ) == PerDrawImageCount );
            }
        }
    }

    TEST_CASE( "Light and decal cluster cull shaders compile for both rendering backends", "[shader][decals][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};
        REQUIRE( glswGetCurrentContext() == nullptr );

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
        };

        const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
        SCOPE_EXIT
        {
            if ( glswGetCurrentContext() != nullptr )
            {
                glswShutdown();
            }
            Attorney::ShaderProgramTestAccess::ClearAtoms();
            Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        const auto oldSlots = Attorney::ShaderProgramTestAccess::BindingSlots();
        SCOPE_EXIT
        {
            Attorney::ShaderProgramTestAccess::BindingSlots() = oldSlots;
        };
        Attorney::ShaderProgramTestAccess::Bindings() = {};
        Attorney::ShaderProgramTestAccess::BindingSlots() = {};
        GFXDevice::RegisterDescriptorSetLayouts();

        Configuration config{};
        config.rendering.numLightsPerCluster = ClusteredLighting::ResolveLightsPerCluster( config.rendering.numLightsPerCluster );
        REQUIRE( config.rendering.decals.enabled );
        bool firstAPI = true;
        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            CAPTURE( api );
            if ( firstAPI )
            {
                REQUIRE( Attorney::ShaderProgramTestAccess::InitThread( api, config ) );
                firstAPI = false;
            }
            else
            {
                REQUIRE( glswShutdown() == 1 );
                REQUIRE( Attorney::ShaderProgramTestAccess::InitGLSW( api, config ) );
            }
            const string shaderPath = Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator;
            REQUIRE( glswSetPath( shaderPath.c_str(), ".glsl" ) == 1 );

            for ( const char* variant : { "lightCull.Compute", "lightCull.Compute.Decals" } )
            {
                CAPTURE( variant );
                ModuleDefines defines;
                ShaderProgram::LoadData data{};
                data._type = ShaderType::COMPUTE;
                data._sourceFile = "lightCull.glsl";
                data._sourceName = variant;
                data._shaderName = data._sourceName;
                eastl::vector_set<U64> atoms{};
                diagnostics.clear();
                Attorney::ShaderProgramTestAccess::Parse( api, defines, data, atoms );
                INFO( diagnostics.c_str() );
                REQUIRE_FALSE( data._sourceCodeGLSL.empty() );
                CHECK( atoms.contains( _ID( "lightInput.cmn" ) ) );

                std::vector<unsigned int> spirv;
                diagnostics.clear();
                const bool compiled = SpirvHelper::GLSLtoSPV( ShaderType::COMPUTE, data._sourceCodeGLSL.c_str(), spirv, api );
                INFO( diagnostics.c_str() );
                REQUIRE( compiled );
                CHECK_FALSE( spirv.empty() );
            }
        }
    }

    TEST_CASE( "Local shadow samplers can be disabled independently on both backends", "[shader][lighting][shadows][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};
        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        SCOPE_EXIT { Attorney::ShaderProgramTestAccess::ClearAtoms(); };

        constexpr auto normalsSlot = to_base( PerPassSlot::SCENE_NORMALS );
        string bindingDefines = Util::StringFormat( "#define PER_PASS_{} {}\n", Names::perPassSlot[normalsSlot], to_U32( normalsSlot ) );
        for ( const PerFrameSlot slot : { PerFrameSlot::SHADOW_LAYERED, PerFrameSlot::SHADOW_SINGLE,
                                          PerFrameSlot::SHADOW_CUBE, PerFrameSlot::LIGHT_SHADOW } )
        {
            bindingDefines += Util::StringFormat( "#define PER_FRAME_{} {}\n", Names::perFrameSlot[to_base( slot )],
                                                  to_U32( to_base( slot ) ) );
        }

        constexpr char host[] = R"(
            #define DISABLE_WORLD_AO
            #define WORLD_AO_LEVEL_COUNT 2
            #define DISABLE_SHADOW_MAPPING_CSM
            #define MAX_CSM_SPLITS_PER_LIGHT 4
            #define MAX_SHADOW_CASTING_DIR_LIGHTS 1
            #define MAX_SHADOW_CASTING_POINT_LIGHTS 1
            #define MAX_SHADOW_CASTING_SPOT_LIGHTS 1
            #define DESCRIPTOR_SET_RESOURCE(S, B) layout(binding = S##_##B)
            #define DESCRIPTOR_SET_RESOURCE_LAYOUT(S, B, L) layout(binding = S##_##B, L)
            #define ACCESS_R readonly
            #define Squared(X) ((X) * (X))
            #define Saturate(X) clamp(X, 0.f, 1.f)
            #define dvd_MinVariance 1e-7f
            #define dvd_LightBleedBias 0.2f
            #define dvd_shadowSettings ivec4(32, 0, 0, 0)
            #define dvd_ViewProjectionMatrix mat4(1.f)
            #define dvd_InverseViewMatrix mat4(1.f)
            #define dvd_ProjectionMatrix mat4(1.f)
            #define unpackNormal(N) vec3(N, 1.f)
            DESCRIPTOR_SET_RESOURCE(PER_PASS, SCENE_NORMALS) uniform sampler2D texSceneNormals;
            #define dvd_CameraPosition vec3(0.f, 2.f, 6.f)
            layout(location = 0) in Vertex { vec4 _vertexW; flat uint _viewAttached; } VAR;
            layout(location = 0) out vec2 visibility;
            #include "shadowMapping.frag"
            void main()
            {
                vec4 dx = dFdx(VAR._vertexW);
                vec4 dy = dFdy(VAR._vertexW);
                visibility.x = getShadowMultiplierSpot(0, 0.1f, dx, dy);
                visibility.y = getShadowMultiplierPoint(0, 0.1f, dx, dy, vec3(1, 0, 0), vec3(0, 0, 0.5));
            }
        )";
        string expanded = host;
        eastl::vector_set<U64> atoms;
        Attorney::ShaderProgramTestAccess::ExpandIncludes( expanded, atoms );
        REQUIRE( atoms.contains( _ID( "shadowMapping.frag" ) ) );
        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            for ( const char* defines : { "", "#define MAIN_DISPLAY_PASS\n", "#define MAIN_DISPLAY_PASS\n#define PREFILTERED_SPOT_SHADOWS\n",
                                          "#define DISABLE_SHADOW_MAPPING_SPOT\n", "#define DISABLE_SHADOW_MAPPING_POINT\n",
                                          "#define DISABLE_SHADOW_MAPPING\n" } )
            {
                CAPTURE( api, defines );
                const string source = string{ "#version 460 core\n" } + defines + bindingDefines + expanded;
                std::vector<unsigned int> spirv;
                REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source.c_str(), spirv, api ) );
            }
        }
    }

    TEST_CASE( "Decal math and parallax atoms compile in fragment and compute shaders for both rendering backends", "[shader][decals][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
            Attorney::ShaderProgramTestAccess::ClearAtoms();
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();

        // Host shaders that call every function in both atoms, so none of them can be compiled away unchecked.
        constexpr char fragmentHost[] = R"(
            #include "decalMath.cmn"
            layout(binding = 0) uniform sampler2DArray decalTextures;
            #define decalSurfaceArray decalTextures
            #define decalColourArray decalTextures
            #define decalNormalArray decalTextures
            #define DECAL_RELIEF_SHADOW
            #define DIRECTIONAL_LIGHT_COUNT 1u
            #define dvd_InverseViewMatrix mat4(1.f)
            #define dvd_ParallaxQuality 2
            struct TestSun { vec4 _directionWV; };
            const TestSun dvd_LightSource[1] = TestSun[1](TestSun(vec4(1.f, -0.2f, 0.f, 0.f)));
            #include "decalParallax.frag"
            #define PARALLAX_HEIGHT_ARRAY decalTextures
            #include "parallax.frag"
            layout(location = 0) in vec4 row0;
            layout(location = 1) in vec4 row1;
            layout(location = 2) in vec4 row2;
            layout(location = 3) in vec4 positionAndLayer;
            layout(location = 4) in vec4 normalAndTime;
            layout(location = 0) out vec4 colourOut;
            void main()
            {
                const vec3 positionW = positionAndLayer.xyz;
                const vec3 local = DecalTransformPoint(row0, row1, row2, positionW);
                if (!DecalInsideBox(local))
                {
                    discard;
                }
                const vec4 sheetCell = vec4(0.25f, 0.25f, 0.f, 0.f);
                const vec2 dUVdx = DecalUVGradient(row0, row1, row2, dFdx(positionW), sheetCell);
                const vec2 dUVdy = DecalUVGradient(row0, row1, row2, dFdy(positionW), sheetCell);
                const vec3 normal = normalize(normalAndTime.xyz);
                const DecalTangentFrame frame = DecalBuildTangentFrame(normal, DecalAxis(row0), DecalAxis(row1));
                const vec3 viewTS = normalize(vec3(dot(frame._tangent, -positionW), dot(frame._bitangent, -positionW), dot(normal, -positionW)));
                parallaxLayer = positionAndLayer.w;
                parallaxChannel = vec4(0.f, 0.f, 0.f, 1.f);
                ParallaxRay ray;
                ray._uvBounds = vec4(sheetCell.z, sheetCell.w, sheetCell.z + sheetCell.x, sheetCell.w + sheetCell.y);
                ray._uv = DecalSubRectUV(DecalBoxUV(local), sheetCell);
                ray._dUVdx = dUVdx;
                ray._dUVdy = dUVdy;
                ray._shift = ParallaxShiftUV(viewTS, vec2(4.f, 1.f), 0.05f);
                ray._curvature = vec3(ParallaxCurvatureToRay(vec2(1.f), vec2(1.f), 0.05f), 0.f);
                const float fade = ParallaxDistanceFade(length(positionW), 15.f, 25.f);
                ray._steps = ParallaxStepCount(abs(viewTS.z), fade, 4, 16);
                ray._flags = PARALLAX_FLAG_CLIP_UV | PARALLAX_FLAG_CURVED;
                const ParallaxHit hit = ParallaxMarch(ray);
                if (hit._clipped)
                {
                    discard;
                }
                const float shadow = ParallaxShadow(ray, hit, ParallaxShiftUV(normalize(vec3(0.3f, 0.2f, 0.9f)), vec2(1.f), 0.05f), 8);
                const vec2 uv = ParallaxReconstructUV(ray._uv, ray._shift, hit._t);
                const float depthOffset = ParallaxDepthOffsetView(hit._t, 0.05f, viewTS);
                const ParallaxHit projected = decalParallaxHit( uv,                       //uv
                                                                dUVdx,                    //dx
                                                                dUVdy,                    //dy
                                                                sheetCell,                //cell
                                                                vec4(0.03, 8, 4, 16),     //settings
                                                                dFdx(positionW),          //px
                                                                dFdy(positionW),          //py
                                                                -positionW,               //toEye
                                                                length(positionW),        //distanceToEye
                                                                uint(positionAndLayer.w), //layer
                                                                true,                     //hasColour
                                                                true,                     //hasSurface
                                                                2 );                      //quality
                const vec4 texel = textureGrad(decalTextures, vec3(projected._uv, positionAndLayer.w), dUVdx, dUVdy);
                const float weight = texel.a * DecalAngleFade(normal, DecalAxis(row2), 0.8f, 0.2f) *
                                     DecalRangeFade(length(positionW), 20.f, 40.f) *
                                     DecalLifetimeFade(normalAndTime.w, 0.f, 4000.f, 1000.f);
                const vec3 blendedNormal = DecalBlendNormal(frame, normalize(texel.xyz * 2.f - 1.f), weight);
                const DecalChannel3 albedo = DecalFold3(DecalChannel3Identity(), texel.rgb, weight, DECAL_BLEND_MULTIPLY);
                const DecalChannel1 roughness = DecalFold1(DecalChannel1Identity(), texel.b, weight, DECAL_BLEND_ALPHA);
                const vec2 visibility = decalLightVisibility( projected, sheetCell.xy, dFdx(positionW), dFdy(positionW), normal );
                colourOut = vec4(DecalApply3(albedo, blendedNormal) * shadow * visibility.x, DecalApply1(roughness, 0.5f) + depthOffset);
            }
        )";
        constexpr char computeHost[] = R"(
            #include "decalMath.cmn"
            layout(local_size_x = 64) in;
            layout(std430, binding = 0) readonly buffer DecalRowsBlock { vec4 decalRows[]; };
            layout(std430, binding = 1) writeonly buffer OverlapBlock { uint overlaps[]; };
            void main()
            {
                const uint index = gl_GlobalInvocationID.x;
                const vec4 row0 = decalRows[index * 3u + 0u];
                const vec4 row1 = decalRows[index * 3u + 1u];
                const vec4 row2 = decalRows[index * 3u + 2u];
                const DecalBounds bounds = DecalBoxBounds(row0, row1, row2);
                const vec3 cellMin = vec3(float(index));
                overlaps[index] = DecalOverlapsAABB(cellMin, cellMin + vec3(1.f), bounds, row0, row1, row2) ? 1u : 0u;
            }
        )";

        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            CAPTURE( api );
            for ( const auto& [stage, host] : { std::pair{ ShaderType::FRAGMENT, fragmentHost }, std::pair{ ShaderType::COMPUTE, computeHost } } )
            {
                CAPTURE( to_base( stage ) );
                string source = host;
                eastl::vector_set<U64> atoms;
                diagnostics.clear();
                Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
                INFO( diagnostics.c_str() );
                REQUIRE_FALSE( source.empty() );
                CHECK( atoms.contains( _ID( "decalMath.cmn" ) ) );
                CHECK( atoms.contains( _ID( "decalParallax.frag" ) ) == ( stage == ShaderType::FRAGMENT ) );
                CHECK( atoms.contains( _ID( "parallax.frag" ) ) == ( stage == ShaderType::FRAGMENT ) );

                source.insert( 0, "#version 460 core\n" );
                std::vector<unsigned int> spirv;
                diagnostics.clear();
                const bool compiled = SpirvHelper::GLSLtoSPV( stage, source.c_str(), spirv, api );
                INFO( diagnostics.c_str() );
                REQUIRE( compiled );
                CHECK_FALSE( spirv.empty() );
                if ( stage == ShaderType::FRAGMENT )
                {
                    source.insert( source.find( '\n' ) + 1u, "#define MATERIAL_DEBUG_VIEWS 1\n" );
                    spirv.clear();
                    REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source.c_str(), spirv, api ) );
                }
            }
        }
    }

    TEST_CASE( "The parallax march template include instantiates twice with different hooks for both rendering backends", "[shader][parallax][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
            Attorney::ShaderProgramTestAccess::ClearAtoms();
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();

        // The standard instantiation reads one array layer. The second reads a procedural field blended with a plain
        // texture, the shape a terrain hook takes, and keeps its state in file-scope variables.
        constexpr char fragmentHost[] = R"(
            layout(binding = 0) uniform sampler2DArray heightTextures;
            layout(binding = 1) uniform sampler2D blendTexture;
            #define texHeight heightTextures
            #define dvd_ParallaxQuality 2
            #define dvd_ParallaxSelfShadow true
            #define MESH_POM
            #define POM_CLIP_UV
            #define POM_CURVATURE
            #define POM_DEPTH_OFFSET
            #define SURFACE_RELIEF_SHADOW
            #include "meshParallax.frag"

            float blendWeight = 0.5f;
            #define PARALLAX_MARCH_NAME BlendedMarch
            #define PARALLAX_SHADOW_NAME BlendedShadow
            #define PARALLAX_SAMPLE_HEIGHT(UV, DX, DY) mix(textureGrad(blendTexture, UV, DX, DY).r, 0.5f + 0.5f * sin(UV.x * 40.f), blendWeight)
            #include "parallaxMarch.cmn"

            layout(location = 0) in vec4 uvAndGradient;
            layout(location = 1) in vec4 viewAndLight;
            layout(location = 0) out vec4 colourOut;
            void main()
            {
                const vec3 viewTS = normalize(viewAndLight.xyz);
                ParallaxRay ray;
                ray._uvBounds = vec4(0.f, 0.f, 1.f, 1.f);
                ray._uv = uvAndGradient.xy;
                ray._dUVdx = dFdx(uvAndGradient.xy);
                ray._dUVdy = dFdy(uvAndGradient.xy);
                ray._shift = ParallaxShiftUV(viewTS, vec2(1.f), 0.05f);
                ray._curvature = vec3(0.f);
                ray._steps = 12;
                ray._flags = 0u;
                const vec2 lightShift = ParallaxShiftUV(normalize(vec3(viewAndLight.w, 0.2f, 0.9f)), vec2(1.f), 0.05f);

                g_meshHitPixels = meshHitPixels( uvAndGradient.xy, viewAndLight.xyz, viewTS, 0.05f );
                const vec4 surface = sampleMeshSlot( heightTextures, uvAndGradient.xyz );
                parallaxLayer = uvAndGradient.z;
                parallaxChannel = vec4(1.f, 0.f, 0.f, 0.f);
                const ParallaxHit meshHit = ParallaxMarch(ray);
                const float meshShadow = ParallaxShadow(ray, meshHit, lightShift, 4) * surfaceShadow( viewTS );

                blendWeight = uvAndGradient.w;
                const ParallaxHit blendedHit = BlendedMarch(ray);
                const float blendedShadow = BlendedShadow(ray, blendedHit, lightShift, 4);
                colourOut = surface * vec4(meshHit._uv * meshShadow, blendedHit._uv * blendedShadow);
            }
        )";

        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            CAPTURE( api );
            string source = fragmentHost;
            eastl::vector_set<U64> atoms;
            diagnostics.clear();
            Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
            INFO( diagnostics.c_str() );
            REQUIRE_FALSE( source.empty() );
            CHECK( atoms.contains( _ID( "meshParallax.frag" ) ) );
            CHECK( atoms.contains( _ID( "parallax.frag" ) ) );
            CHECK( atoms.contains( _ID( "parallaxMarch.cmn" ) ) );
            CHECK( atoms.contains( _ID( "parallaxMath.cmn" ) ) );

            source.insert( 0, "#version 460 core\n" );
            std::vector<unsigned int> spirv;
            diagnostics.clear();
            const bool compiled = SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source.c_str(), spirv, api );
            INFO( diagnostics.c_str() );
            REQUIRE( compiled );
            CHECK_FALSE( spirv.empty() );
            source.insert( source.find( '\n' ) + 1u, "#define MATERIAL_DEBUG_VIEWS 1\n" );
            spirv.clear();
            REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source.c_str(), spirv, api ) );
        }
    }

    TEST_CASE( "Terrain height blending and parallax compile with ordinary and mirrored tiles", "[shader][terrain][parallax][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        SCOPE_EXIT
        {
            Attorney::ShaderProgramTestAccess::ClearAtoms();
        };

        const auto features = GENERATE( "#define TERRAIN_POM\n", "#define TERRAIN_HEIGHT_BLEND\n",
                                        "#define TERRAIN_POM\n#define TERRAIN_HEIGHT_BLEND\n" );
        const bool covered = GENERATE( false, true );
        constexpr char HOST[] = R"(
            #define _NODE_BUFFERED_INPUT_CMN_
            #define dvd_ParallaxQuality 2
            #define dvd_ParallaxSelfShadow true
            #define MAIN_DISPLAY_PASS
            #if defined( TERRAIN_POM )
                #define SURFACE_RELIEF_SHADOW
            #endif
            #define TERRAIN_FINE_RADIUS 6.000000000e+00
            #define MAX_TEXTURE_LAYERS 2
            const vec2 CURRENT_TILE_FACTORS[12] = vec2[12](
                vec2( 1.f ), vec2( 2.f ), vec2( 1.f ), vec2( 0.5f ),
                vec2( 1.f ), vec2( 1.f ), vec2( 2.f, 1.f ), vec2( 1.f ),
                vec2( 3.f ), vec2( 3.f ), vec2( 3.f ), vec2( 3.f ) );
            layout( binding = PER_DRAW_TEX_2 ) uniform sampler2DArray texRoughness;
            layout( location = 2 ) in Data { vec4 _vertexW; } VAR;
            layout( binding = PER_DRAW_TEX_1 ) uniform sampler2DArray texOpacityMap;
            layout( binding = PER_DRAW_TEX_5 ) uniform sampler2DArray texMetalness;
            #include "texturing.frag"
            #include "terrainParallax.frag"

            layout( location = 0 ) in vec2 uv;
            layout( location = 1 ) in vec3 eyeTS;
            layout( location = 0 ) out vec2 _detailUV;
            void main()
            {
                const vec3 ray = terrainNeedsRay( eyeTS, 0.f, 0u ) ? eyeTS : vec3( 0.f );
                _detailUV = terrainDetailUV( uv * 512.f,                 //baseUV
                                             uv,                         //splatUV
                                             ray,                        //eyeTS
                                             0.f,                        //submerged
                                             length( eyeTS ),            //distanceToEye
                                             0u );                       //ring
            #if defined( TERRAIN_POM )
                g_terrainFrameWV = mat3( 1.f );
                _detailUV *= surfaceShadow( normalize( eyeTS ) );
            #endif
            }
        )";

        TerrainDescriptor terrain{};
        terrain._textureLayers = 2u;
        AddVariable( terrain, "red0_mat", "grass" );
        AddVariable( terrain, "alpha1_mat", "mud" );
        if ( covered )
        {
            terrain._coverLayer._material = "leaves";
        }

        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            for ( const bool mirrored : { false, true } )
            {
                CAPTURE( api, mirrored, features, covered );
                string source;
                for ( const PerDrawSlot slot : { PerDrawSlot::TEX_1, PerDrawSlot::TEX_2, PerDrawSlot::TEX_5 } )
                {
                    source += Util::StringFormat( "#define PER_DRAW_{} {}\n",
                                                  Names::perDrawSlot[to_base( slot )],
                                                  to_U32( to_base( slot ) ) );
                }
                source += features;
                if ( covered )
                {
                    source += "#define SKY_OPENNESS_UV vec4( 0.f, 0.f, 1.f, 1.f )\n#define GROUND_COVER_OPENNESS vec2( 0.9f, 0.7f )\n";
                }
                source += BuildTerrainLayerReliefLookup( TerrainDescriptor::LayerReliefs{}, 3u );
                source += BuildTerrainChannelLookup( terrain );
                source += HOST;
                eastl::vector_set<U64> atoms;
                Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
                REQUIRE_FALSE( source.empty() );
                CHECK( atoms.contains( _ID( "parallaxMarch.cmn" ) ) );
                if ( mirrored )
                {
                    source.insert( 0, "#define REDUCE_TEXTURE_TILE_ARTIFACT\n" );
                }
                source.insert( 0, "#version 460 core\n" );
                std::vector<unsigned int> spirv;
                REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source.c_str(), spirv, api ) );
                CHECK_FALSE( spirv.empty() );
                source.insert( source.find( '\n' ) + 1u, "#define MATERIAL_DEBUG_VIEWS 1\n" );
                spirv.clear();
                REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source.c_str(), spirv, api ) );
            }
        }
    }

    TEST_CASE( "Ground blend and growth on solids compile alone and together for both rendering backends", "[shader][vegetation][render_smoke]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        SCOPE_EXIT
        {
            Attorney::ShaderProgramTestAccess::ClearAtoms();
        };

        constexpr char BLEND[]  = "#define GROUND_BLEND_HEIGHT 0.3f\n"
                                  "#define TERRAIN_MAP_UV vec4( 0.f, 0.f, 1.f, 1.f )\n"
                                  "#define GROUND_VARIATION vec4( 0.02f, 0.5f, 0.2f, 0.f )\n";
        constexpr char GROWTH[] = "#define SURFACE_GROWTH 0.8f\n"
                                  "#define SURFACE_GROWTH_TILE 0.9f\n";
        constexpr char SKY[]    = "#define SKY_OPENNESS_MAP texSpecular\n"
                                  "#define SKY_OPENNESS_UV vec4( 0.f, 0.f, 1.f, 1.f )\n";
        constexpr char COVER[]  = "#define GROUND_COVER_OPENNESS vec2( 0.9f, 0.7f )\n"
                                  "#define GROUND_COVER_VARIATION vec2( 0.4f, 0.6f )\n";
        // A solid whose own maps fill the sky openness slot still blends into the ground, but grows nothing
        const string features = GENERATE_COPY( string{ BLEND },
                                               string{ BLEND } + SKY,
                                               string{ BLEND } + SKY + COVER,
                                               string{ GROWTH } + SKY,
                                               string{ BLEND } + GROWTH + SKY,
                                               string{ BLEND } + GROWTH + SKY + COVER );
        constexpr char HOST[] = R"(
            #define dvd_ViewMatrix mat4( 1.f )
            #define dvd_InverseViewMatrix mat4( 1.f )
            #define MATERIAL_IDX 0
            #define dvd_IsDoubleSided( MATERIAL ) ( MATERIAL > 0.f )
            #define Saturate( X ) clamp( X, 0.f, 1.f )
            #define ToLinear( COLOUR ) COLOUR
            const float dvd_Materials[1] = float[1]( 1.f );
            layout( binding = 0 ) uniform sampler2DArray texDiffuse1;
            layout( binding = 1 ) uniform sampler2DArray texSpecular;
            layout( binding = 2 ) uniform sampler2DArray texEmissive;
            layout( location = 0 ) in Data
            {
                vec4 _anchoredPosition;
                vec3 _normalWV;
            } VAR;
            #include "groundedSurface.frag"

            layout( location = 0 ) out vec4 colourOut;
            layout( location = 1 ) out vec4 normalOut;
            void main()
            {
                colourOut = vec4( groundedAlbedo( vec3( 0.5f ) ), groundedRoughness( 0.5f ) );
                normalOut = vec4( groundedNormalWV( VAR._normalWV ), groundedSheen() );
            }
        )";

        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            CAPTURE( api, features );
            string source = features + HOST;
            eastl::vector_set<U64> atoms;
            Attorney::ShaderProgramTestAccess::ExpandIncludes( source, atoms );
            REQUIRE_FALSE( source.empty() );
            CHECK( atoms.contains( _ID( "groundedSurface.frag" ) ) );
            source.insert( 0, "#version 460 core\n" );
            std::vector<unsigned int> spirv;
            REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source.c_str(), spirv, api ) );
            CHECK_FALSE( spirv.empty() );
        }
    }

    TEST_CASE( "OIT composition shader variants match their output and sampler contracts", "[shader][render_smoke][oit]" )
    {
        const NonInteractiveAssertions nonInteractive{};
        REQUIRE( nonInteractive._ready );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ShaderCompilerLifetime compilerLifetime{};
        const ConsoleScope console{};
        REQUIRE( glswGetCurrentContext() == nullptr );

        string diagnostics;
        size_t callbackID = Console::BindConsoleOutput( [&]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::ERR )
            {
                diagnostics.append( entry._text );
            }
        } );
        SCOPE_EXIT
        {
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            CHECK( unbound );
        };

        const auto oldBindings = Attorney::ShaderProgramTestAccess::Bindings();
        SCOPE_EXIT
        {
            if ( glswGetCurrentContext() != nullptr )
            {
                glswShutdown();
            }
            Attorney::ShaderProgramTestAccess::ClearAtoms();
            Attorney::ShaderProgramTestAccess::Bindings() = oldBindings;
        };

        Attorney::ShaderProgramTestAccess::InitAtomLocations();
        for ( U8 set = 0u; set < to_base( DescriptorSetUsage::COUNT ); ++set )
        {
            for ( U8 slot = 0u; slot < MAX_BINDINGS_PER_DESCRIPTOR_SET; ++slot )
            {
                Attorney::ShaderProgramTestAccess::Bindings()[set][slot]._glBinding = to_U8( set * MAX_BINDINGS_PER_DESCRIPTOR_SET + slot );
            }
        }

        Configuration config{};
        bool firstAPI = true;
        for ( const RenderAPI api : { RenderAPI::Vulkan, RenderAPI::OpenGL } )
        {
            if ( firstAPI )
            {
                REQUIRE( Attorney::ShaderProgramTestAccess::InitThread( api, config ) );
                firstAPI = false;
            }
            else
            {
                REQUIRE( glswShutdown() == 1 );
                REQUIRE( Attorney::ShaderProgramTestAccess::InitGLSW( api, config ) );
            }
            const string shaderPath = Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator;
            REQUIRE( glswSetPath( shaderPath.c_str(), ".glsl" ) == 1 );

            for ( const bool writeNormals : { false, true } )
            {
                for ( const bool useMSAA : { false, true } )
                {
                    CAPTURE( api, writeNormals, useMSAA );
                    ModuleDefines defines;
                    if ( !writeNormals ) defines.emplace_back( "OIT_COLOUR_ONLY" );
                    if ( useMSAA ) defines.emplace_back( "USE_MSAA_TARGET" );

                    ShaderProgram::LoadData data{};
                    data._type = ShaderType::FRAGMENT;
                    data._sourceFile = "OITComposition.glsl";
                    data._sourceName = "OITComposition.Fragment";
                    data._shaderName = data._sourceName;
                    eastl::vector_set<U64> atoms{};
                    diagnostics.clear();
                    Attorney::ShaderProgramTestAccess::Parse( api, defines, data, atoms );
                    INFO( diagnostics.c_str() );
                    REQUIRE_FALSE( data._sourceCodeGLSL.empty() );
                    CHECK( atoms.contains( _ID( "utility.frag" ) ) );

                    std::vector<unsigned int> spirv;
                    diagnostics.clear();
                    const bool compiled = SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, data._sourceCodeGLSL.c_str(), spirv, api );
                    INFO( diagnostics.c_str() );
                    REQUIRE( compiled );

                    if ( api == RenderAPI::Vulkan )
                    {
                        Reflection::Data reflection{};
                        REQUIRE( SpirvHelper::BuildReflectionData( ShaderType::FRAGMENT, spirv, api, reflection ) );
                        CHECK( reflection._fragmentOutputs[to_base( GFXDevice::ScreenTargets::ALBEDO )] );
                        CHECK( reflection._fragmentOutputs[to_base( GFXDevice::ScreenTargets::NORMALS )] == writeNormals );
                        CHECK( reflection._images.size() == 2u );
                        for ( const auto& image : reflection._images )
                        {
                            CHECK( image._bindingSet == to_base( DescriptorSetUsage::PER_DRAW ) );
                            CHECK( image._isMultiSampled == useMSAA );
                        }
                        for ( const PerDrawSlot slot : { PerDrawSlot::TEX_0, PerDrawSlot::TEX_1 } )
                        {
                            CHECK( std::ranges::any_of( reflection._images, [slot]( const Reflection::ImageEntry& image )
                            {
                                return image._bindingSlot == to_base( slot );
                            } ) );
                        }
                    }
                }
            }
        }
    }

    TEST_CASE( "Cached loose uniforms preserve stage layout assignments", "[shader][cache][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const ConsoleScope console{};

        const auto makeUniform = []( const char* name )
        {
            Reflection::UniformDeclaration result{};
            result._name = name;
            result._type = "uint";
            result._typeHash = _ID( result._type.c_str() );
            return result;
        };
        Reflection::UniformsSet vertexUniforms{};
        vertexUniforms.emplace( makeUniform( "INDIRECT_DATA_IDX" ) );
        vertexUniforms.emplace( makeUniform( "dvd_terrainChunkOffset" ) );
        Reflection::UniformsSet fragmentUniforms{};
        fragmentUniforms.emplace( makeUniform( "INDIRECT_DATA_IDX" ) );
        Reflection::UniformsSet thirdUniforms{};
        thirdUniforms.emplace( makeUniform( "thirdUniform" ) );

        ShaderProgram::UniformBlockLayouts blocks{};
        CHECK( Attorney::ShaderProgramTestAccess::FindUniformBlockIndex( blocks, vertexUniforms ) == 0u );
        blocks[0] = vertexUniforms;
        CHECK( Attorney::ShaderProgramTestAccess::FindUniformBlockIndex( blocks, fragmentUniforms ) == 1u );
        blocks[1] = fragmentUniforms;
        CHECK( Attorney::ShaderProgramTestAccess::FindUniformBlockIndex( blocks, vertexUniforms ) == 0u );
        CHECK( Attorney::ShaderProgramTestAccess::FindUniformBlockIndex( blocks, thirdUniforms ) == Reflection::INVALID_BINDING_INDEX );

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path tempDir = getTemporaryDirectory().fileSystemPath() /
                                              ( "divide-shader-uniforms-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ tempDir } ) == FileError::NONE );
        const std::filesystem::path cacheFile = tempDir / "vertex.refl";
        SCOPE_EXIT
        {
            CHECK( removeDirectory( ResourcePath{ tempDir } ) == FileError::NONE );
        };

        ShaderProgram::LoadData original{};
        original._uniforms = vertexUniforms;
        original._reflectionData._uniformBlockBindingIndex = to_base( PerDrawSlot::UBO_0 );
        const eastl::vector_set<U64> originalAtoms{ _ID( "vegetationData.cmn" ) };
        original._sourceFingerprint = 0x0123456789ABCDEFull;
        REQUIRE( Reflection::SaveReflectionData( ResourcePath{ tempDir.string() }, ResourcePath{ "vertex.refl" },
                                                 original._reflectionData, original._uniforms, originalAtoms,
                                                 original._sourceFingerprint ) == FileError::NONE );

        ShaderProgram::LoadData restored{};
        eastl::vector_set<U64> restoredAtoms{};
        REQUIRE( Reflection::LoadReflectionData( ResourcePath{ tempDir.string() }, ResourcePath{ "vertex.refl" },
                                                 restored._reflectionData, restored._uniforms, restoredAtoms,
                                                 restored._sourceFingerprint ) );
        CHECK( restored._uniforms == vertexUniforms );
        CHECK( restoredAtoms == originalAtoms );
        CHECK( restored._sourceFingerprint == original._sourceFingerprint );

        U8 blockIndex = Reflection::INVALID_BINDING_INDEX;
        blocks = {};
        REQUIRE( Attorney::ShaderProgramTestAccess::CachedUniformBlockMatches( blocks, restored, blockIndex ) );
        REQUIRE( blockIndex == 0u );
        blocks[blockIndex] = restored._uniforms;
        CHECK( Attorney::ShaderProgramTestAccess::FindUniformBlockIndex( blocks, fragmentUniforms ) == 1u );

        blocks = {};
        blocks[0] = fragmentUniforms;
        CHECK_FALSE( Attorney::ShaderProgramTestAccess::CachedUniformBlockMatches( blocks, restored, blockIndex ) );
        CHECK( blockIndex == 1u );

        const ShaderProgram::LoadData noUniforms{};
        CHECK( Attorney::ShaderProgramTestAccess::CachedUniformBlockMatches( blocks, noUniforms, blockIndex ) );
        CHECK( blockIndex == Reflection::INVALID_BINDING_INDEX );
    }

    TEST_CASE( "Shader stage fingerprints follow the source file and every included atom", "[shader][cache]" )
    {
        static_assert( ShaderCache::HashSourceText( "void main()\r\n{\r\n}\r\n" ) == ShaderCache::HashSourceText( "void main()\n{\n}\n" ) );
        static_assert( ShaderCache::HashSourceText( "void main()\n{\n}\n" ) != ShaderCache::HashSourceText( "void main()\n{ }\n" ) );
        static_assert( ShaderCache::CombineFingerprint( 1u, 2u ) != ShaderCache::CombineFingerprint( 2u, 1u ) );

        using Access = Attorney::ShaderProgramTestAccess;

        Access::ClearSourceHashes();
        SCOPE_EXIT
        {
            Access::ClearSourceHashes();
        };

        constexpr U64 lighting = _ID( "lighting.cmn" );
        constexpr U64 shadows = _ID( "shadows.frag" );
        constexpr U64 unrelated = _ID( "unrelated.cmn" );
        const eastl::vector_set<U64> atoms{ lighting, shadows };

        U64 fingerprint = U64_MAX;
        CHECK_FALSE( Access::SourceFingerprint( "stage.glsl", atoms, fingerprint ) );
        CHECK( fingerprint == 0u );

        Access::SetSourceHash( _ID( "stage.glsl" ), 11u );
        Access::SetSourceHash( lighting, 22u );
        CHECK_FALSE( Access::SourceFingerprint( "stage.glsl", atoms, fingerprint ) );
        CHECK( fingerprint == 0u );

        Access::SetSourceHash( shadows, 33u );
        REQUIRE( Access::SourceFingerprint( "stage.glsl", atoms, fingerprint ) );
        CHECK( fingerprint != 0u );

        U64 unchanged = 0u;
        Access::SetSourceHash( unrelated, 44u );
        REQUIRE( Access::SourceFingerprint( "stage.glsl", atoms, unchanged ) );
        CHECK( unchanged == fingerprint );

        U64 atomEdited = 0u;
        Access::SetSourceHash( shadows, 34u );
        REQUIRE( Access::SourceFingerprint( "stage.glsl", atoms, atomEdited ) );
        CHECK( atomEdited != fingerprint );

        U64 sourceEdited = 0u;
        Access::SetSourceHash( shadows, 33u );
        Access::SetSourceHash( _ID( "stage.glsl" ), 12u );
        REQUIRE( Access::SourceFingerprint( "stage.glsl", atoms, sourceEdited ) );
        CHECK( sourceEdited != fingerprint );

        U64 noAtoms = 0u;
        REQUIRE( Access::SourceFingerprint( "stage.glsl", {}, noAtoms ) );
        CHECK( noAtoms != sourceEdited );
    }

    TEST_CASE( "Shader source hashes are refreshed from disk and dropped with the file", "[shader][cache]" )
    {
        using Access = Attorney::ShaderProgramTestAccess;

        const ScopedTempDirectory tempDir{ "divide-shader-hashes-" };
        const ResourcePath& directory = tempDir._path;
        Access::ClearSourceHashes();
        SCOPE_EXIT
        {
            Access::ClearSourceHashes();
        };

        const auto writeAtom = [&directory]( const std::string_view text )
        {
            REQUIRE( writeFile( directory, "probe.cmn", text.data(), text.size(), FileType::BINARY ) == FileError::NONE );
        };

        const eastl::vector_set<U64> atoms{ _ID( "probe.cmn" ) };
        Access::SetSourceHash( _ID( "stage.glsl" ), 1u );

        writeAtom( "float probe;\n" );
        REQUIRE( Access::RefreshSourceHash( directory, "probe.cmn" ) );
        U64 original = 0u;
        REQUIRE( Access::SourceFingerprint( "stage.glsl", atoms, original ) );

        // Rewriting the same text only moves the file's write time, which must not invalidate anything
        writeAtom( "float probe;\r\n" );
        REQUIRE( Access::RefreshSourceHash( directory, "probe.cmn" ) );
        U64 rewritten = 0u;
        REQUIRE( Access::SourceFingerprint( "stage.glsl", atoms, rewritten ) );
        CHECK( rewritten == original );

        writeAtom( "vec2 probe;\n" );
        REQUIRE( Access::RefreshSourceHash( directory, "probe.cmn" ) );
        U64 edited = 0u;
        REQUIRE( Access::SourceFingerprint( "stage.glsl", atoms, edited ) );
        CHECK( edited != original );

        REQUIRE( deleteFile( directory, "probe.cmn" ) == FileError::NONE );
        CHECK_FALSE( Access::RefreshSourceHash( directory, "probe.cmn" ) );
        U64 missing = U64_MAX;
        CHECK_FALSE( Access::SourceFingerprint( "stage.glsl", atoms, missing ) );
        CHECK( missing == 0u );
    }

    TEST_CASE( "Every shader source and include resolves to a hashed file", "[shader][cache]" )
    {
        using Access = Attorney::ShaderProgramTestAccess;

        platformInitRunListener::PlatformInit();
        Access::InitAtomLocations();
        Access::ClearSourceHashes();
        SCOPE_EXIT
        {
            Access::ClearSourceHashes();
        };
        Access::HashShaderSources();
        Access::SetSourceHash( _ID( "include-coverage-probe" ), 1u );

        // A cached stage is only as valid as its atom list, so an include the startup scan cannot key would be rebuilt on every run
        size_t sourceCount = 0u;
        size_t includeCount = 0u;
        const auto checkFile = [&]( const ResourcePath& directory, const ResourcePath& file )
        {
            const string fileName = file.string();
            INFO( "Shader file: " << fileName.c_str() );

            U64 fingerprint = 0u;
            if ( hasExtension( file, "glsl" ) )
            {
                ++sourceCount;
                CHECK( Access::SourceFingerprint( fileName, {}, fingerprint ) );
            }

            std::string text;
            const FileError readError = readFile( directory, fileName, FileType::TEXT, text );
            REQUIRE( ( readError == FileError::NONE || readError == FileError::FILE_EMPTY ) );
            std::istringstream stream( text );
            std::string line;
            while ( std::getline( stream, line ) )
            {
                const auto match = ctre::match<Paths::g_includePattern>( line );
                if ( !match )
                {
                    continue;
                }

                const std::string include = match.get<1>().str();
                INFO( "Include: " << include );
                ++includeCount;
                CHECK( Access::SourceFingerprint( "include-coverage-probe", { _ID( include.c_str() ) }, fingerprint ) );
            }
        };

        vector<ResourcePath> pending{ Paths::Shaders::GLSL::g_GLSLShaderLoc };
        while ( !pending.empty() )
        {
            const ResourcePath directory = pending.back();
            pending.pop_back();

            vector<ResourcePath> names;
            if ( getFilesInDirectory( directory, names ) )
            {
                for ( const ResourcePath& name : names )
                {
                    checkFile( directory, name );
                }
            }

            names.clear();
            if ( getAllDirectoriesInDirectory( directory, names ) )
            {
                for ( const ResourcePath& name : names )
                {
                    pending.push_back( directory / name );
                }
            }
        }

        CHECK( sourceCount > 0u );
        CHECK( includeCount > 0u );
    }

    TEST_CASE( "Driver input keys follow the exact text or SPIR-V handed to the driver", "[shader][cache]" )
    {
        ShaderProgram::ShaderLoadData stages{};
        ShaderProgram::LoadData& vertex = stages[to_base( ShaderType::VERTEX )];
        vertex._type = ShaderType::VERTEX;
        vertex._sourceFingerprint = 7u;
        vertex._sourceCodeGLSL = "void main() { gl_Position = vec4( 0.0 ); }";
        vertex._sourceCodeSpirV = { 0x07230203u, 1u, 2u };
        ShaderProgram::LoadData& fragment = stages[to_base( ShaderType::FRAGMENT )];
        fragment._type = ShaderType::FRAGMENT;
        fragment._sourceFingerprint = 9u;
        fragment._sourceCodeGLSL = Util::StringFormat(
            "layout(binding = {}) uniform dvd_UniformBlock_0 {{ vec4 colour; }};", to_base( PerDrawSlot::UBO_0 ) );
        fragment._sourceCodeSpirV = { 0x07230203u, 3u, 4u };

        const U64 glslKey = ShaderProgram::DriverInputKey( stages, false );
        const U64 spirvKey = ShaderProgram::DriverInputKey( stages, true );
        CHECK( glslKey != 0u );
        CHECK( spirvKey != 0u );
        CHECK( glslKey != spirvKey );
        CHECK( ShaderProgram::DriverInputKey( stages, false ) == glslKey );

        // Same sources, different generated text: an earlier stage moved this stage's loose uniform block
        ShaderProgram::ShaderLoadData movedBlock = stages;
        movedBlock[to_base( ShaderType::FRAGMENT )]._sourceCodeGLSL = Util::StringFormat(
            "layout(binding = {}) uniform dvd_UniformBlock_1 {{ vec4 colour; }};", to_base( PerDrawSlot::UBO_1 ) );
        CHECK( ShaderProgram::DriverInputKey( movedBlock, false ) != glslKey );
        CHECK( ShaderProgram::DriverInputKey( movedBlock, true ) == spirvKey );

        ShaderProgram::ShaderLoadData recompiled = stages;
        recompiled[to_base( ShaderType::VERTEX )]._sourceCodeSpirV.back() = 5u;
        CHECK( ShaderProgram::DriverInputKey( recompiled, true ) != spirvKey );
        CHECK( ShaderProgram::DriverInputKey( recompiled, false ) == glslKey );

        // A stage that only kept its GLSL still keys the SPIR-V path by what it would hand over
        ShaderProgram::ShaderLoadData textOnly = stages;
        textOnly[to_base( ShaderType::FRAGMENT )]._sourceCodeSpirV.clear();
        CHECK( ShaderProgram::DriverInputKey( textOnly, true ) != spirvKey );
        CHECK( ShaderProgram::DriverInputKey( textOnly, true ) != 0u );

        ShaderProgram::ShaderLoadData swappedStage = stages;
        std::swap( swappedStage[to_base( ShaderType::VERTEX )]._sourceCodeGLSL, swappedStage[to_base( ShaderType::FRAGMENT )]._sourceCodeGLSL );
        CHECK( ShaderProgram::DriverInputKey( swappedStage, false ) != glslKey );

        ShaderProgram::ShaderLoadData uncacheable = stages;
        uncacheable[to_base( ShaderType::FRAGMENT )]._sourceFingerprint = 0u;
        CHECK( ShaderProgram::DriverInputKey( uncacheable, false ) == 0u );
        CHECK( ShaderProgram::DriverInputKey( uncacheable, true ) == 0u );
    }

    TEST_CASE( "Only single-sampled 2D samplers are exempt from the 2D-only SPIR-V sampler fallback", "[shader][opengl_spirv]" )
    {
        Reflection::Data stage{};
        CHECK_FALSE( Reflection::SamplesNon2DTexture( stage ) );

        for ( U8 type = 0u; type < to_base( TextureType::COUNT ); ++type )
        {
            for ( const bool multiSampled : { false, true } )
            {
                const TextureType textureType = static_cast<TextureType>( type );
                CAPTURE( Names::textureType[type], multiSampled );

                Reflection::Data sampled{};
                Reflection::ImageEntry& sampler = sampled._images.emplace_back();
                sampler._combinedImageSampler = true;
                sampler._textureType = textureType;
                sampler._isMultiSampled = multiSampled;
                CHECK( Reflection::SamplesNon2DTexture( sampled ) == (textureType != TextureType::TEXTURE_2D || multiSampled) );

                // Storage images keep their real target under SPIR-V
                Reflection::Data stored{};
                Reflection::ImageEntry& image = stored._images.emplace_back();
                image._combinedImageSampler = false;
                image._isWriteTarget = true;
                image._textureType = textureType;
                image._isMultiSampled = multiSampled;
                CHECK_FALSE( Reflection::SamplesNon2DTexture( stored ) );
            }
        }

        Reflection::ImageEntry& planar = stage._images.emplace_back();
        planar._combinedImageSampler = true;
        planar._textureType = TextureType::TEXTURE_2D;
        CHECK_FALSE( Reflection::SamplesNon2DTexture( stage ) );
        Reflection::ImageEntry& cube = stage._images.emplace_back();
        cube._combinedImageSampler = true;
        cube._textureType = TextureType::TEXTURE_CUBE_MAP;
        CHECK( Reflection::SamplesNon2DTexture( stage ) );
    }

    TEST_CASE( "A separable fallback exposes only linked stages until a complete reload", "[shader][warmup]" )
    {
        using Mask = gl46core::UseProgramStageMask;
        ShaderProgram::ShaderLoadData stages{};
        auto& vertex    = stages[to_base( ShaderType::VERTEX )];
        auto& fragment  = stages[to_base( ShaderType::FRAGMENT )];
        vertex._type    = ShaderType::VERTEX;
        fragment._type  = ShaderType::FRAGMENT;
        vertex._compiled = true;
        using Usage = Reflection::PushConstantsState;
        vertex._reflectionData._pushConstantsState   = Usage::USED_SLOT_1;
        fragment._reflectionData._pushConstantsState = Usage::USED_SLOT_2;

        const auto partial = glShader::LinkedStages( stages );
        CHECK_FALSE( partial.complete() );
        CHECK( partial._pushConstants == Usage::USED_SLOT_1 );
        CHECK( partial._linked == Mask::GL_VERTEX_SHADER_BIT );
        CHECK( partial._missing == Mask::GL_FRAGMENT_SHADER_BIT );

        fragment._compiled = true;
        const auto full = glShader::LinkedStages( stages );
        CHECK( full.complete() );
        CHECK( full._pushConstants == Usage::USED_BOTH );
        CHECK( full._linked == ( Mask::GL_VERTEX_SHADER_BIT | Mask::GL_FRAGMENT_SHADER_BIT ) );
        CHECK( full._missing == Mask::GL_NONE_BIT );
    }

    TEST_CASE( "OpenGL programs hand all their stages to the driver as SPIR-V or none of them", "[shader][opengl_spirv]" )
    {
        const auto addSampler = []( ShaderProgram::LoadData& stage, const TextureType type )
        {
            Reflection::ImageEntry& sampler = stage._reflectionData._images.emplace_back();
            sampler._combinedImageSampler = true;
            sampler._textureType = type;
        };

        ShaderProgram::ShaderLoadData stages{};
        for ( U8 support = 0u; support <= to_base( GLSPIRVSupport::COUNT ); ++support )
        {
            CHECK_FALSE( glShader::UsesSPIRVInput( static_cast<GLSPIRVSupport>( support ), true, stages ) );
        }

        ShaderProgram::LoadData& vertex = stages[to_base( ShaderType::VERTEX )];
        vertex._type = ShaderType::VERTEX;
        vertex._sourceCodeGLSL = "void main() { gl_Position = vec4( 0.0 ); }";
        vertex._sourceCodeSpirV = { 0x07230203u, 1u, 2u };
        ShaderProgram::LoadData& fragment = stages[to_base( ShaderType::FRAGMENT )];
        fragment._type = ShaderType::FRAGMENT;
        fragment._sourceCodeGLSL = "void main() {}";
        fragment._sourceCodeSpirV = { 0x07230203u, 3u, 4u };
        addSampler( fragment, TextureType::TEXTURE_2D );

        for ( U8 support = 0u; support <= to_base( GLSPIRVSupport::COUNT ); ++support )
        {
            CAPTURE( support );
            const GLSPIRVSupport driver = static_cast<GLSPIRVSupport>( support );
            const bool driverTakesSPIRV = driver == GLSPIRVSupport::SAMPLER_2D_ONLY || driver == GLSPIRVSupport::FULL;
            CHECK( glShader::UsesSPIRVInput( driver, true, stages ) == driverTakesSPIRV );
            CHECK_FALSE( glShader::UsesSPIRVInput( driver, false, stages ) );
        }

        // One stage sampling a non-2D texture moves the whole program to GLSL on a 2D-only driver
        ShaderProgram::ShaderLoadData shadowed = stages;
        addSampler( shadowed[to_base( ShaderType::FRAGMENT )], TextureType::TEXTURE_2D_ARRAY );
        CHECK( glShader::UsesSPIRVInput( GLSPIRVSupport::FULL, true, shadowed ) );
        CHECK_FALSE( glShader::UsesSPIRVInput( GLSPIRVSupport::SAMPLER_2D_ONLY, true, shadowed ) );

        // GL cannot link a SPIR-V shader with a GLSL one
        ShaderProgram::ShaderLoadData textOnly = stages;
        textOnly[to_base( ShaderType::FRAGMENT )]._sourceCodeSpirV.clear();
        CHECK_FALSE( glShader::UsesSPIRVInput( GLSPIRVSupport::FULL, true, textOnly ) );
        CHECK_FALSE( glShader::UsesSPIRVInput( GLSPIRVSupport::SAMPLER_2D_ONLY, true, textOnly ) );
    }

    TEST_CASE( "Pipeline cache saves wait for compilation to settle but never indefinitely", "[shader][cache]" )
    {
        constexpr U64 quiet = Config::Vulkan::PIPELINE_CACHE_SAVE_QUIET_US;
        constexpr U64 maxDelay = Config::Vulkan::PIPELINE_CACHE_SAVE_MAX_DELAY_US;
        constexpr U64 first = 1'000'000u;
        static_assert( quiet < maxDelay );

        static_assert( !PipelineCacheSaveDue( first, first, first ) );
        static_assert( !PipelineCacheSaveDue( first + quiet - 1u, first, first ) );
        static_assert( PipelineCacheSaveDue( first + quiet, first, first ) );

        // Pipelines that keep arriving postpone the save, up to the maximum delay
        static_assert( !PipelineCacheSaveDue( first + maxDelay - 1u, first, first + maxDelay - 2u ) );
        static_assert( PipelineCacheSaveDue( first + maxDelay, first, first + maxDelay - 1u ) );
        SUCCEED();
    }

    TEST_CASE( "Driver binaries load only when intact and written for the same driver and content", "[shader][cache]" )
    {
        constexpr U64 driver = 0x1111222233334444ull;
        constexpr U64 content = 0x5555666677778888ull;
        constexpr U32 payloadFormat = 0x8740u;

        const ScopedTempDirectory tempDir{ "divide-shader-binaries-" };

        vector<Byte> payload( 1027u );
        for ( size_t i = 0u; i < payload.size(); ++i )
        {
            payload[i] = Byte{ to_U8( ( i * 31u + 7u ) % 251u ) };
        }

        const ResourcePath& directory = tempDir._path;
        vector<Byte> file{};
        CHECK_FALSE( ShaderCache::ReadBinary( directory, "program.bin", file ) );
        CHECK( file.empty() );

        REQUIRE( ShaderCache::WriteBinary( directory, "program.bin", ShaderCache::MakeBinaryHeader( driver, content, payloadFormat, payload ), payload ) );
        REQUIRE( ShaderCache::ReadBinary( directory, "program.bin", file ) );
        CHECK_FALSE( fileExists( directory, "program.bin.tmp" ) );
        CHECK_FALSE( ShaderCache::WriteBinary( directory, "empty.bin", ShaderCache::MakeBinaryHeader( driver, content, payloadFormat, {} ), {} ) );
        CHECK_FALSE( fileExists( directory, "empty.bin" ) );

        U32 format = 0u;
        const std::span<const Byte> restored = ShaderCache::ValidateBinary( file, driver, content, format );
        REQUIRE( restored.size() == payload.size() );
        CHECK( std::equal( restored.begin(), restored.end(), payload.begin() ) );
        CHECK( format == payloadFormat );

        const auto rejected = [&]( const std::span<const Byte> candidate, const U64 driverHash, const U64 contentKey )
        {
            U32 ignoredFormat = 0u;
            return ShaderCache::ValidateBinary( candidate, driverHash, contentKey, ignoredFormat ).empty();
        };

        // Legacy OpenGL binaries may contain a subset of the stages under the original content key.
        CHECK( glShader::ProgramBinaryKey( 0u ) == 0u );
        CHECK( rejected( file, driver, glShader::ProgramBinaryKey( content ) ) );
        CHECK( rejected( file, driver + 1u, content ) );
        CHECK( rejected( file, driver, content + 1u ) );
        CHECK( rejected( {}, driver, content ) );
        CHECK( rejected( std::span<const Byte>{ file }.first( sizeof( ShaderCache::BinaryHeader ) ), driver, content ) );
        CHECK( rejected( std::span<const Byte>{ file }.first( file.size() - 1u ), driver, content ) );

        vector<Byte> damagedPayload = file;
        damagedPayload.back() ^= Byte{ 1u };
        CHECK( rejected( damagedPayload, driver, content ) );

        vector<Byte> grown = file;
        grown.push_back( Byte{ 0u } );
        CHECK( rejected( grown, driver, content ) );

        ShaderCache::BinaryHeader header{};
        std::memcpy( &header, file.data(), sizeof( header ) );
        const auto withHeader = [&file]( const ShaderCache::BinaryHeader& replacement )
        {
            vector<Byte> copy = file;
            std::memcpy( copy.data(), &replacement, sizeof( replacement ) );
            return copy;
        };

        ShaderCache::BinaryHeader wrongMagic = header;
        wrongMagic._magic ^= 1u;
        CHECK( rejected( withHeader( wrongMagic ), driver, content ) );

        ShaderCache::BinaryHeader wrongVersion = header;
        ++wrongVersion._version;
        CHECK( rejected( withHeader( wrongVersion ), driver, content ) );
        CHECK_FALSE( rejected( withHeader( header ), driver, content ) );

        // A newer binary replaces the previous one in place
        payload.resize( 64u );
        REQUIRE( ShaderCache::WriteBinary( directory, "program.bin", ShaderCache::MakeBinaryHeader( driver, content + 1u, payloadFormat, payload ), payload ) );
        REQUIRE( ShaderCache::ReadBinary( directory, "program.bin", file ) );
        CHECK( rejected( file, driver, content ) );
        CHECK( ShaderCache::ValidateBinary( file, driver, content + 1u, format ).size() == payload.size() );
    }

    TEST_CASE( "Cache pruning keeps the variant in use and the most recently used others", "[shader][cache]" )
    {
        const auto stale = []( const std::initializer_list<ShaderCache::Variant> variants, const std::string_view current, const size_t keepCount, const I64 protectedSince = I64_MAX )
        {
            return ShaderCache::SelectStaleVariants( std::span{ variants.begin(), variants.size() }, current, keepCount, protectedSince );
        };
        const auto names = []( const std::initializer_list<const char*> expected )
        {
            vector<string> ret;
            for ( const char* name : expected )
            {
                ret.emplace_back( name );
            }
            return ret;
        };

        const std::initializer_list<ShaderCache::Variant> variants =
        {
            { "header-oldest", 10 },
            { "header-current", 5 },
            { "header-newest", 40 },
            { "header-middle", 20 },
            { "header-recent", 30 }
        };

        CHECK( stale( variants, "header-current", 5u ).empty() );
        CHECK( stale( variants, "header-current", 8u ).empty() );
        CHECK( stale( variants, "header-current", 4u ) == names( { "header-oldest" } ) );
        CHECK( stale( variants, "header-current", 2u ) == names( { "header-recent", "header-middle", "header-oldest" } ) );

        // The variant in use is kept even when it is the least recently stamped one and nothing else may stay
        CHECK( stale( variants, "header-current", 1u ) == names( { "header-newest", "header-recent", "header-middle", "header-oldest" } ) );
        CHECK( stale( variants, "header-current", 0u ) == names( { "header-newest", "header-recent", "header-middle", "header-oldest" } ) );

        // A variant in use that has no folder yet still takes one of the kept slots
        CHECK( stale( variants, "header-new", 4u ) == names( { "header-oldest", "header-current" } ) );

        // Equal stamps resolve by name, so the choice does not depend on directory order
        CHECK( stale( { { "header-b", 7 }, { "header-current", 7 }, { "header-a", 7 }, { "header-c", 7 } }, "header-current", 2u ) == names( { "header-b", "header-c" } ) );
        CHECK( stale( {}, "header-current", 4u ).empty() );

        // Variants used within the grace period stay, whatever their rank
        CHECK( stale( variants, "header-current", 1u, 30 ) == names( { "header-middle", "header-oldest" } ) );
        CHECK( stale( variants, "header-current", 1u, 0 ).empty() );
    }

    TEST_CASE( "Cache pruning deletes only stale variant folders", "[shader][cache]" )
    {
        const ScopedTempDirectory tempDir{ "divide-shader-variants-" };
        const ResourcePath& directory = tempDir._path;

        constexpr I64 hour = 60 * 60;
        const I64 now = fileSystemTimeNow();
        const auto age = [&directory, now]( const std::string_view name, const I64 hours )
        {
            REQUIRE( setPathLastWriteTime( directory / name, now - hours * hour ) == FileError::NONE );
        };
        const auto makeVariant = [&]( const std::string_view name, const I64 hours )
        {
            constexpr std::string_view stage = "void main() {}";
            REQUIRE( writeFile( directory / name / "preprocess-v3" / "Text", "stage.vert", stage.data(), stage.size(), FileType::TEXT ) == FileError::NONE );
            age( name, hours );
        };
        const auto makeFile = [&]( const std::string_view name )
        {
            constexpr std::string_view kept = "kept";
            REQUIRE( writeFile( directory, name, kept.data(), kept.size(), FileType::TEXT ) == FileError::NONE );
        };
        const auto exists = [&directory]( const std::string_view name )
        {
            return pathExists( directory / name ) || fileExists( directory, name );
        };

        // The variant in use carries the oldest stamp: only pruning itself marks it as used
        makeVariant( "header-current", 500 );
        makeVariant( "header-yesterday", 24 );
        makeVariant( "header-last-week", 168 );
        makeVariant( "header-last-month", 720 );
        makeVariant( "old-layout", 9000 );
        makeFile( "header-is-a-file" );
        makeFile( "pipeline_cache_1002_7550.dvd" );
        age( "header-is-a-file", 9000 );

        const U32 prunedBefore = ShaderCache::GetStats()._variantsPruned.load();

        // Every folder is a variant, including ones left behind by an older cache layout
        CHECK( ShaderCache::PruneVariants( directory, "header-current", 4u, std::chrono::hours{ 1 } ) == 1u );
        CHECK_FALSE( exists( "old-layout" ) );
        I64 stamped = 0;
        REQUIRE( pathLastWriteTime( directory / "header-current", stamped ) == FileError::NONE );
        CHECK( stamped >= now );

        CHECK( ShaderCache::PruneVariants( directory, "header-current", 2u, std::chrono::hours{ 1 } ) == 2u );
        CHECK( fileExists( directory / "header-current" / "preprocess-v3" / "Text", "stage.vert" ) );
        CHECK( exists( "header-yesterday" ) );
        CHECK_FALSE( exists( "header-last-week" ) );
        CHECK_FALSE( exists( "header-last-month" ) );
        CHECK( exists( "header-is-a-file" ) );
        CHECK( exists( "pipeline_cache_1002_7550.dvd" ) );
        CHECK( ShaderCache::GetStats()._variantsPruned.load() == prunedBefore + 3u );

        // A later run on another variant keeps the one this run stamped ahead of the older folder
        makeVariant( "header-next", 0 );
        CHECK( ShaderCache::PruneVariants( directory, "header-next", 2u, std::chrono::hours{ 1 } ) == 1u );
        CHECK( exists( "header-current" ) );
        CHECK_FALSE( exists( "header-yesterday" ) );

        // Another instance that started within the grace period keeps its folder even past the kept count
        makeVariant( "header-other-instance", 2 );
        CHECK( ShaderCache::PruneVariants( directory, "header-next", 1u, std::chrono::hours{ 3 } ) == 0u );
        CHECK( exists( "header-other-instance" ) );
        CHECK( exists( "header-current" ) );
        // header-current was stamped by its own prune above, so it is still inside a one hour grace period
        CHECK( ShaderCache::PruneVariants( directory, "header-next", 1u, std::chrono::hours{ 1 } ) == 1u );
        CHECK_FALSE( exists( "header-other-instance" ) );
        CHECK( exists( "header-current" ) );

        CHECK( ShaderCache::PruneVariants( directory / "missing", "header-current", 2u, std::chrono::hours{ 1 } ) == 0u );
    }

    TEST_CASE( "Push constant detection preserves declarations and identifier boundaries", "[shader][push_constants][render_smoke]" )
    {
        using State = Reflection::PushConstantsState;
        const auto detect = []( const char* source, const RenderAPI api )
        {
            return Attorney::ShaderProgramTestAccess::DetectPushConstantsUsage( source, api );
        };

        CHECK( detect( "", RenderAPI::OpenGL ) == State::NOT_USED );
        CHECK( detect( "float unrelated = 0.0;\n/*Engine define: PushData0 PushData1 */\n", RenderAPI::OpenGL ) == State::NOT_USED );
        CHECK( detect( "layout(location = 18) uniform vec4 PushData0;\r\nlayout(binding=19) uniform vec4 PushData1;\n",
                       RenderAPI::OpenGL ) == State::NOT_USED );
        CHECK( detect( "vec4 PushData0;\r\nvec4 PushData1;\n", RenderAPI::Vulkan ) == State::NOT_USED );
        CHECK( detect( "vec4 PushData0;\n", RenderAPI::OpenGL ) == State::USED_SLOT_1 );
        CHECK( detect( "layout(location=18) uniform vec4 PushData0;\n", RenderAPI::Vulkan ) == State::USED_SLOT_1 );
        CHECK( detect( "PushData0[0].x;\n", RenderAPI::OpenGL ) == State::USED_SLOT_1 );
        CHECK( detect( "PushData1[0].x;\n", RenderAPI::Vulkan ) == State::USED_SLOT_2 );
        CHECK( detect( "PushData0[0] + PushData1[0];\n", RenderAPI::OpenGL ) == State::USED_BOTH );
        CHECK( detect( "notPushData0; PushData0suffix; _PushData1; PushData1_;\n", RenderAPI::OpenGL ) == State::NOT_USED );
        CHECK( detect( "/*Engine define: PushData0 */\n(PushData1);\n", RenderAPI::OpenGL ) == State::USED_SLOT_2 );
        CHECK( detect( "PushDa\rta0[0];\r\n", RenderAPI::Vulkan ) == State::USED_SLOT_1 );
    }

    TEST_CASE( "Shader cache directories distinguish every render backend", "[shader][cache]" )
    {
        platformInitRunListener::PlatformInit();
        eastl::set<std::filesystem::path> directories;
        for ( U8 index = 0u; index < to_base( RenderAPI::COUNT ); ++index )
        {
            const RenderAPI api = static_cast<RenderAPI>( index );
            CAPTURE( Names::renderAPI[index] );
            const ResourcePath directory = ShaderCache::BackendDirectory( api );
            CHECK( directory.fileSystemPath() == Names::renderAPI[index] );
            CHECK( directories.insert( directory.fileSystemPath() ).second );
        }
    }

    TEST_CASE( "Cached SPIR-V rejects incomplete words", "[shader][cache][render_smoke]" )
    {
        const std::array<SpvWord, 2u> expected{ 0x07230203u, 0x00010600u };
        const std::string bytes{ reinterpret_cast<const char*>( expected.data() ), sizeof( expected ) };
        std::vector<SpvWord> output{};
        std::istringstream complete{ bytes };
        REQUIRE( Attorney::ShaderProgramTestAccess::ReadCachedSPIRV( complete, output ) );
        CHECK( std::ranges::equal( output, expected ) );

        std::istringstream truncated{ bytes.substr( 0u, bytes.size() - 1u ) };
        CHECK_FALSE( Attorney::ShaderProgramTestAccess::ReadCachedSPIRV( truncated, output ) );
        CHECK( output.empty() );
        std::istringstream empty{};
        CHECK_FALSE( Attorney::ShaderProgramTestAccess::ReadCachedSPIRV( empty, output ) );
        CHECK( output.empty() );
    }
}
