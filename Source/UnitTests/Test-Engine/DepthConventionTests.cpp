// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/DepthConvention.h"
#include "Platform/Video/RenderBackend/Vulkan/Textures/Headers/vkTexture.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"

#define Z_TEST_SIGMA 0.00001f
#define INV_Z_TEST_SIGMA 0.99999f
#include "../../../Assets/Shaders/glsl/common/depthConvention.cmn"

namespace Divide
{
    namespace
    {
        [[nodiscard]] F32 ProjectDepth( const mat4<F32>& projection, const F32 viewDistance ) noexcept
        {
            const float4 clip = projection * float4{ 0.f, 0.f, -viewDistance, 1.f };
            return clip.z / clip.w;
        }

        template<bool reverseDepth>
        void CheckProjectionConvention()
        {
            constexpr F32 nearPlane = 0.1f;
            constexpr F32 farPlane = 1000.f;
            const float2 zPlanes{ nearPlane, farPlane };

            const mat4<F32> perspective = Camera::Perspective<true, reverseDepth>( 60.f, 16.f / 9.f, nearPlane, farPlane );
            const mat4<F32> ortho = Camera::Ortho<true, reverseDepth>( -10.f, 10.f, -8.f, 8.f, nearPlane, farPlane );
            const mat4<F32> frustum = Camera::FrustumMatrix<true, reverseDepth>( -nearPlane, nearPlane, -nearPlane, nearPlane, nearPlane, farPlane );
            const F32 expectedNear = reverseDepth ? 1.f : 0.f;
            const F32 expectedFar = reverseDepth ? 0.f : 1.f;

            for ( const F32 viewDistance : { nearPlane, 1.f, 100.f, farPlane } )
            {
                CAPTURE( reverseDepth, viewDistance );
                const F32 perspectiveDepth = ProjectDepth( perspective, viewDistance );
                const F32 linearDepth = reverseDepth ? ToLinearDepth_REVERSED( perspectiveDepth, zPlanes ) : ToLinearDepth_FORWARD( perspectiveDepth, zPlanes );
                // Forward depth loses float precision near the far plane; that loss is what reversed depth removes.
                CHECK( linearDepth == Catch::Approx( viewDistance ).epsilon( reverseDepth ? 0.0001f : 0.001f ) );
                CHECK( ViewDistanceFromDepth( perspectiveDepth, perspective.m ) == Catch::Approx( viewDistance ).epsilon( 0.0001f ) );
            }

            CHECK( ProjectDepth( perspective, nearPlane ) == Catch::Approx( expectedNear ).margin( 0.0001f ) );
            CHECK( ProjectDepth( perspective, farPlane ) == Catch::Approx( expectedFar ).margin( 0.0001f ) );
            CHECK( ProjectDepth( ortho, nearPlane ) == Catch::Approx( expectedNear ).margin( 0.0001f ) );
            CHECK( ProjectDepth( ortho, farPlane ) == Catch::Approx( expectedFar ).margin( 0.0001f ) );
            CHECK( ProjectDepth( frustum, nearPlane ) == Catch::Approx( expectedNear ).margin( 0.0001f ) );
            CHECK( ProjectDepth( frustum, farPlane ) == Catch::Approx( expectedFar ).margin( 0.0001f ) );
        }
    }

    TEST_CASE( "Depth convention helpers translate forward render state symmetrically", "[depth_convention]" )
    {
        constexpr std::array comparisons{
            ComparisonFunction::NEVER,
            ComparisonFunction::LESS,
            ComparisonFunction::EQUAL,
            ComparisonFunction::LEQUAL,
            ComparisonFunction::GREATER,
            ComparisonFunction::NEQUAL,
            ComparisonFunction::GEQUAL,
            ComparisonFunction::ALWAYS
        };
        constexpr std::array reversed{
            ComparisonFunction::NEVER,
            ComparisonFunction::GREATER,
            ComparisonFunction::EQUAL,
            ComparisonFunction::GEQUAL,
            ComparisonFunction::LESS,
            ComparisonFunction::NEQUAL,
            ComparisonFunction::LEQUAL,
            ComparisonFunction::ALWAYS
        };
        for ( size_t i = 0u; i < comparisons.size(); ++i )
        {
            CHECK( ToDeviceDepthCompare<false>( comparisons[i] ) == comparisons[i] );
            CHECK( ToDeviceDepthCompare<true>( comparisons[i] ) == reversed[i] );
            CHECK( ToDeviceDepthCompare<true>( reversed[i] ) == comparisons[i] );
        }
        CHECK( DepthNear<false> == 0.f );
        CHECK( DepthFar<false> == 1.f );
        CHECK( DepthNear<true> == 1.f );
        CHECK( DepthFar<true> == 0.f );
        CHECK( ToDeviceDepth<false>( 1.f ) == 1.f );
        CHECK( ToDeviceDepth<true>( 1.f ) == 0.f );
        CHECK( ToDeviceDepth<true>( ToDeviceDepth<true>( 0.25f ) ) == Catch::Approx( 0.25f ) );
        CHECK( ToDeviceDepthBias<false>( 2.f ) == 2.f );
        CHECK( ToDeviceDepthBias<true>( 2.f ) == -2.f );
        CHECK( ToDeviceDepthBias<true>( ToDeviceDepthBias<true>( 2.f ) ) == 2.f );
    }

    TEST_CASE( "Forward and reversed projection matrices reconstruct the same view distance", "[depth_convention][camera]" )
    {
        CheckProjectionConvention<false>();
        CheckProjectionConvention<true>();
    }

    TEST_CASE( "Frustum planes and cascade shadow depth are invariant under reversed projection", "[depth_convention][camera][shadows]" )
    {
        constexpr F32 nearPlane = 0.1f;
        constexpr F32 farPlane = 1000.f;
        const mat4<F32> forwardProjection = Camera::Perspective<true, false>( 60.f, 16.f / 9.f, nearPlane, farPlane );
        const mat4<F32> reversedProjection = Camera::Perspective<true, true>( 60.f, 16.f / 9.f, nearPlane, farPlane );

        Frustum forwardFrustum;
        Frustum reversedFrustum;
        forwardFrustum.computePlanes( forwardProjection, false );
        reversedFrustum.computePlanes( reversedProjection, true );
        for ( size_t plane = 0u; plane < forwardFrustum.planes().size(); ++plane )
        {
            for ( size_t component = 0u; component < 4u; ++component )
            {
                CHECK( forwardFrustum.planes()[plane]._equation[component] ==
                       Catch::Approx( reversedFrustum.planes()[plane]._equation[component] ).epsilon( 0.0002f ).margin( 0.0001f ) );
            }
        }

        const std::array<float3, to_base( FrustumPoints::COUNT )> forwardCorners = [&]()
        {
            std::array<float3, to_base( FrustumPoints::COUNT )> corners{};
            forwardFrustum.getCornersWorldSpace( corners );
            return corners;
        }();
        const std::array<float3, to_base( FrustumPoints::COUNT )> reversedCorners = [&]()
        {
            std::array<float3, to_base( FrustumPoints::COUNT )> corners{};
            reversedFrustum.getCornersWorldSpace( corners );
            return corners;
        }();
        for ( size_t corner = 0u; corner < forwardCorners.size(); ++corner )
        {
            CHECK( forwardCorners[corner].x == Catch::Approx( reversedCorners[corner].x ).epsilon( 0.0002f ).margin( 0.001f ) );
            CHECK( forwardCorners[corner].y == Catch::Approx( reversedCorners[corner].y ).epsilon( 0.0002f ).margin( 0.001f ) );
            CHECK( forwardCorners[corner].z == Catch::Approx( reversedCorners[corner].z ).epsilon( 0.0002f ).margin( 0.001f ) );
        }

        for ( const float3 center : { float3{ 0.f, 0.f, -1.f }, float3{ 20.f, 1.f, -80.f }, float3{ 0.f, 0.f, -1200.f } } )
        {
            CHECK( forwardFrustum.ContainsSphere( center, 2.f ) == reversedFrustum.ContainsSphere( center, 2.f ) );
            const BoundingBox box{ center - float3{ 1.f }, center + float3{ 1.f } };
            CHECK( forwardFrustum.ContainsBoundingBox( box ) == reversedFrustum.ContainsBoundingBox( box ) );
        }

        const mat4<F32> forwardOrtho = Camera::Ortho<true, false>( -10.f, 10.f, -10.f, 10.f, nearPlane, 100.f );
        const mat4<F32> reversedOrtho = Camera::Ortho<true, true>( -10.f, 10.f, -10.f, 10.f, nearPlane, 100.f );
        const mat4<F32> forwardShadow = ShadowMap::BiasedViewProjection( forwardOrtho, false );
        const mat4<F32> reversedShadow = ShadowMap::BiasedViewProjection( reversedOrtho, true );
        for ( const F32 viewDistance : { nearPlane, 5.f, 100.f } )
        {
            const float4 position{ 2.f, -3.f, -viewDistance, 1.f };
            const float4 forwardResult = forwardShadow * position;
            const float4 reversedResult = reversedShadow * position;
            CHECK( forwardResult.z / forwardResult.w == Catch::Approx( reversedResult.z / reversedResult.w ).margin( 0.0001f ) );
        }

        CameraSnapshot snapshot{};
        forwardProjection.getInverse( snapshot._invProjectionMatrix );
        snapshot._invViewMatrix = MAT4_IDENTITY;
        snapshot._zPlanes = { nearPlane, farPlane };
        const float4 forwardSlice = ShadowMap::CascadeSliceSphere( snapshot, 0.1f, 0.8f, false );
        reversedProjection.getInverse( snapshot._invProjectionMatrix );
        const float4 reversedSlice = ShadowMap::CascadeSliceSphere( snapshot, 0.1f, 0.8f, true );
        for ( size_t component = 0u; component < 4u; ++component )
        {
            CHECK( forwardSlice[component] == Catch::Approx( reversedSlice[component] ).margin( 0.001f ) );
        }
    }

    TEST_CASE( "Depth convention shader helpers preserve forward semantics and mirror reversed depth", "[depth_convention][shader]" )
    {
        using std::max;
        using std::min;

        const float2 zPlanes{ 0.1f, 1000.f };
        for ( const F32 depth : { 0.f, 0.1f, 0.5f, 0.9f, 1.f } )
        {
            CHECK( DEPTH_FARTHEST_FORWARD( depth, 0.5f ) == max( depth, 0.5f ) );
            CHECK( DEPTH_FARTHEST_REVERSED( depth, 0.5f ) == min( depth, 0.5f ) );
            CHECK( DEPTH_NEAREST_FORWARD( depth, 0.5f ) == min( depth, 0.5f ) );
            CHECK( DEPTH_NEAREST_REVERSED( depth, 0.5f ) == max( depth, 0.5f ) );
            CHECK( LIGHT_DEPTH_FROM_DEVICE_REVERSED( 1.f - depth ) == Catch::Approx( LIGHT_DEPTH_FROM_DEVICE_FORWARD( depth ) ) );
            CHECK( IS_SKY_DEPTH_REVERSED( 1.f - depth ) == IS_SKY_DEPTH_FORWARD( depth ) );
            CHECK( ToLinearDepth_REVERSED( 1.f - depth, zPlanes ) == Catch::Approx( ToLinearDepth_FORWARD( depth, zPlanes ) ).epsilon( 0.001f ) );
        }
        CHECK( SKY_CLIP_Z_FORWARD( 3.f ) == 3.f - Z_TEST_SIGMA );
        CHECK( SKY_CLIP_Z_REVERSED( 3.f ) == Z_TEST_SIGMA );
        CHECK( DEPTH_BEHIND_FORWARD( 0.8f, 0.4f ) == Catch::Approx( 0.4f ) );
        CHECK( DEPTH_BEHIND_REVERSED( 0.2f, 0.6f ) == Catch::Approx( 0.4f ) );

        // The names stand in for the GLSL qualifiers, valued by the direction the written depth may move
        constexpr F32 depth_greater = 1.f;
        constexpr F32 depth_less = -1.f;
        CHECK( DEPTH_FARTHEST_FORWARD( 0.5f, 0.5f + 0.25f * DEPTH_RECEDING_LAYOUT_FORWARD ) == 0.75f );
        CHECK( DEPTH_FARTHEST_REVERSED( 0.5f, 0.5f + 0.25f * DEPTH_RECEDING_LAYOUT_REVERSED ) == 0.25f );
    }

    TEST_CASE( "Hi-Z occlusion keeps near-plane intersections and equal-depth surfaces in both conventions", "[depth_convention][renderer][vegetation][hiz]" )
    {
        struct CornerCase
        {
            F32 _w;
            F32 _forwardZ;
            bool _projectable;
        };
        constexpr std::array<CornerCase, 5> corners{ {
            { -1.f, 0.5f, false },
            { 0.f, 0.5f, false },
            { 1.f, 0.f, false },
            { 1.f, -0.1f, false },
            { 1.f, 0.5f, true }
        } };
        for ( const CornerCase& corner : corners )
        {
            CAPTURE( corner._w, corner._forwardZ );
            CHECK( HIZ_PROJECTABLE_CORNER_FORWARD( corner._w, corner._forwardZ ) == corner._projectable );
            CHECK( HIZ_PROJECTABLE_CORNER_REVERSED( corner._w, corner._w - corner._forwardZ ) == corner._projectable );
        }

        struct OcclusionCase
        {
            F32 _nearest;
            F32 _hiZDepth;
            bool _occluded;
        };
        constexpr std::array<OcclusionCase, 5> occlusion{ {
            { 0.5f, 0.5f, false },
            { 0.500001f, 0.5f, false },
            { 0.1f, 0.5f, false },
            { 0.99f, 1.f, false },
            { 0.8f, 0.5f, true }
        } };
        for ( const OcclusionCase& test : occlusion )
        {
            CAPTURE( test._nearest, test._hiZDepth );
            CHECK( HIZ_OCCLUDED_FORWARD( test._nearest, test._hiZDepth ) == test._occluded );
            CHECK( HIZ_OCCLUDED_REVERSED( 1.f - test._nearest, 1.f - test._hiZDepth ) == test._occluded );
        }
    }

    TEST_CASE( "Hi-Z culls the same bounds behind an occluder in both conventions", "[depth_convention][renderer][vegetation][hiz]" )
    {
        using std::max;
        using std::min;

        const mat4<F32> forward = Camera::Perspective<true, false>( 60.f, 16.f / 9.f, 0.1f, 1000.f );
        const mat4<F32> reversed = Camera::Perspective<true, true>( 60.f, 16.f / 9.f, 0.1f, 1000.f );
        const auto deviceDepth = []( const mat4<F32>& projection, const F32 viewDistance )
        {
            const float4 clip = projection * float4{ 0.f, 0.f, -viewDistance, 1.f };
            return clip.z / clip.w;
        };

        U32 culled = 0u;
        for ( const F32 fartherOccluder : { 0.5f, 2.f, 10.f, 50.f, 200.f, 500.f } )
        {
            const F32 closerOccluder = fartherOccluder * 0.5f;
            const F32 forwardHiZ = DEPTH_FARTHEST_FORWARD( deviceDepth( forward, closerOccluder ), deviceDepth( forward, fartherOccluder ) );
            const F32 reversedHiZ = DEPTH_FARTHEST_REVERSED( deviceDepth( reversed, closerOccluder ), deviceDepth( reversed, fartherOccluder ) );
            CHECK_FALSE( HIZ_OCCLUDED_FORWARD( deviceDepth( forward, 900.f ), ToDeviceDepth<false>( 1.f ) ) );
            CHECK_FALSE( HIZ_OCCLUDED_REVERSED( deviceDepth( reversed, 900.f ), ToDeviceDepth<true>( 1.f ) ) );

            for ( const F32 radius : { 0.1f, 1.f, 8.f } )
            {
                for ( F32 centre = 0.2f; centre < 990.f; centre *= 1.03f )
                {
                    CAPTURE( fartherOccluder, radius, centre );
                    bool projectableForward = true;
                    bool projectableReversed = true;
                    F32 nearestForward = 1.f;
                    F32 nearestReversed = 0.f;
                    for ( const F32 side : { -1.f, 1.f } )
                    {
                        const float4 corner{ side * radius, radius, side * radius - centre, 1.f };
                        const float4 clipForward = forward * corner;
                        const float4 clipReversed = reversed * corner;
                        projectableForward = projectableForward && HIZ_PROJECTABLE_CORNER_FORWARD( clipForward.w, clipForward.z );
                        projectableReversed = projectableReversed && HIZ_PROJECTABLE_CORNER_REVERSED( clipReversed.w, clipReversed.z );
                        nearestForward = DEPTH_NEAREST_FORWARD( nearestForward, clipForward.z / clipForward.w );
                        nearestReversed = DEPTH_NEAREST_REVERSED( nearestReversed, clipReversed.z / clipReversed.w );
                    }
                    REQUIRE( projectableForward == projectableReversed );

                    const F32 nearestDistance = centre - radius;
                    if ( !projectableForward )
                    {
                        CHECK( nearestDistance < 0.11f );
                        continue;
                    }

                    const bool occludedForward = HIZ_OCCLUDED_FORWARD( nearestForward, forwardHiZ );
                    const bool occludedReversed = HIZ_OCCLUDED_REVERSED( nearestReversed, reversedHiZ );
                    if ( nearestDistance <= fartherOccluder )
                    {
                        CHECK_FALSE( occludedForward );
                        CHECK_FALSE( occludedReversed );
                    }
                    const bool withinRoundingOfTolerance = std::abs( ( reversedHiZ - nearestReversed ) - 0.00001f ) <= 0.0000005f;
                    if ( !withinRoundingOfTolerance )
                    {
                        CHECK( occludedForward == occludedReversed );
                    }
                    culled += occludedReversed ? 1u : 0u;
                }
            }
        }
        CHECK( culled > 100u );
    }

    TEST_CASE( "Shader depth defines match the engine depth convention", "[depth_convention][shader]" )
    {
        CHECK( DepthConventionShaderDefines<false>()[0] == "#define DEPTH_REVERSED 0" );
        CHECK( DepthConventionShaderDefines<true>()[0] == "#define DEPTH_REVERSED 1" );
        CHECK( DepthConventionShaderDefines()[0] == ( Config::Depth::REVERSE_Z ? "#define DEPTH_REVERSED 1" : "#define DEPTH_REVERSED 0" ) );
        CHECK( DepthConventionShaderDefines()[1] == ( Config::Depth::REVERSE_Z ? "#define DEPTH_NEAR 1.f" : "#define DEPTH_NEAR 0.f" ) );
        CHECK( DepthConventionShaderDefines()[2] == ( Config::Depth::REVERSE_Z ? "#define DEPTH_FAR 0.f" : "#define DEPTH_FAR 1.f" ) );
    }

    TEST_CASE( "Depth-stencil initialization converts depth without touching stencil", "[depth_convention][vulkan]" )
    {
        TextureDescriptor descriptor{};
        descriptor._packing = GFXImagePacking::DEPTH_STENCIL;
        const vkTexture::InitialClearPlan forward = vkTexture::MakeInitialClearPlan( descriptor, false );
        const vkTexture::InitialClearPlan reversed = vkTexture::MakeInitialClearPlan( descriptor, true );
        CHECK( forward._depthStencil.depth == 1.f );
        CHECK( reversed._depthStencil.depth == 0.f );
        CHECK( forward._depthStencil.stencil == 0u );
        CHECK( reversed._depthStencil.stencil == 0u );
    }

    TEST_CASE( "Shader depth-direction assumptions use the shared convention helpers", "[depth_convention][shader][coverage]" )
    {
        struct AuditedLine
        {
            std::string_view _file;
            std::string_view _code;
            std::string_view _reason;
        };
        static constexpr std::array<AuditedLine, 18> auditedLines{ {
            { "baseVertexShaders.glsl", "gl_Position.zw = vec2(0, 1)", "full-screen triangle; its pipelines do not depth test" },
            { "EdgeDetection.glsl", "gl_Position.zw = vec2(0, 1)", "full-screen triangle; its pipeline does not depth test" },
            { "SMAA.glsl", "gl_Position.zw = vec2(0, 1)", "full-screen triangle; its pipelines do not depth test" },
            { "InfiniteGrid.glsl", "gl_FragDepth = computeDepth(", "projects through the camera matrix, so it follows the convention" },
            { "display.glsl", "gl_FragDepth = texture(", "copies stored device depth unchanged" },
            { "fragmentatoms/debug.frag", "GetClusterZIndex( gl_FragCoord.z )", "the cluster slice comes from ViewDistanceFromDepth, which uses the projection" },
            { "fragmentatoms/vsm.frag", "LIGHT_DEPTH_FROM_DEVICE( gl_FragCoord.z )", "moments go through the convention helper" },
            { "sky.glsl", "gl_Position.z = SKY_CLIP_Z(", "sky depth goes through the convention helper" },
            { "particles.glsl", "ViewDistanceFromDepth(gl_FragCoord.z", "the soft-particle fade compares view distances from the projection" },
            { "common/lightInput.cmn", "// Cluster depth slice from window-space depth (gl_FragCoord.z)", "comment" },
            { "FXAA.glsl", ", 0.0, 1.0);", "geometry-stage full-screen quad; the FXAA pipeline does not load it and uses the 2D state block, which does not depth test" },
            { "blur.glsl", ", 0.0, 1.0);", "geometry-stage full-screen quad for the shadow blur pipelines, which use the 2D state block and do not depth test" },
            { "grass.glsl", "gl_Position = vec4(2.f, 2.f, 2.f, 1.f);", "moves culled blades outside the clip volume in x and y, so depth does not matter" },
            { "display.glsl", "normalLenSq >= 0.9999f", "compares resolved normal agreement, not depth" },
            { "fragmentatoms/shadowMapping.frag", "smoothstep(0.995f, 0.9999f, dot(n, plane.xyz))", "compares contact-plane normal agreement, not depth" },
            { "material.glsl", "layout( DEPTH_RECEDING_LAYOUT ) out float gl_FragDepth;", "the write direction comes from the convention helper" },
            { "material.glsl", "gl_FragDepth = gl_FragCoord.z;", "keeps the rasterised depth unchanged" },
            { "material.glsl", "gl_FragDepth = DEPTH_FARTHEST( gl_FragCoord.z, computeDepth(", "relief depth projects through the camera matrix and keeps the farther depth through the convention helper" }
        } };
        static constexpr std::array<std::string_view, 6> rawDepthTokens{
            "gl_FragCoord.z", "gl_FragDepth", "gl_Position.z", "Z_TEST_SIGMA", "INV_Z_TEST_SIGMA", "0.9999"
        };
        struct DepthArgument
        {
            std::string_view _call;
            size_t _index;
        };
        static constexpr std::array<DepthArgument, 3> depthArguments{ {
            { "ViewSpacePos(", 1u },
            { "UnprojectPoint(", 2u },
            { "gl_Position = vec4(", 2u }
        } };

        const auto trim = []( const std::string_view text ) noexcept
        {
            const size_t first = text.find_first_not_of( " \t\r" );
            if ( first == std::string_view::npos )
            {
                return std::string_view{};
            }
            return text.substr( first, text.find_last_not_of( " \t\r" ) - first + 1u );
        };
        const auto isNumericLiteral = []( std::string_view text ) noexcept
        {
            if ( !text.empty() && (text.back() == 'f' || text.back() == 'F') )
            {
                text.remove_suffix( 1u );
            }
            return !text.empty() &&
                   text.find_first_of( "0123456789" ) != std::string_view::npos &&
                   text.find_first_not_of( "0123456789.+-" ) == std::string_view::npos;
        };
        // Returns the argument at argumentIndex of the call whose opening parenthesis ends at openEnd, skipping commas nested in inner calls.
        const auto callArgument = [&]( const std::string_view line, size_t openEnd, const size_t argumentIndex ) noexcept
        {
            size_t depth = 0u;
            size_t index = 0u;
            size_t argumentStart = openEnd;
            for ( size_t i = openEnd; i < line.size(); ++i )
            {
                const char c = line[i];
                if ( c == '(' )
                {
                    ++depth;
                }
                else if ( (c == ',' || c == ')') && depth == 0u )
                {
                    if ( index == argumentIndex )
                    {
                        return trim( line.substr( argumentStart, i - argumentStart ) );
                    }
                    if ( c == ')' )
                    {
                        break;
                    }
                    ++index;
                    argumentStart = i + 1u;
                }
                else if ( c == ')' )
                {
                    --depth;
                }
            }
            return std::string_view{};
        };
        const auto usesRawDepth = [&]( const std::string_view line ) noexcept
        {
            for ( const std::string_view token : rawDepthTokens )
            {
                if ( line.find( token ) != std::string_view::npos )
                {
                    return true;
                }
            }
            for ( const DepthArgument& argument : depthArguments )
            {
                for ( size_t call = line.find( argument._call ); call != std::string_view::npos; call = line.find( argument._call, call + 1u ) )
                {
                    if ( isNumericLiteral( callArgument( line, call + argument._call.size(), argument._index ) ) )
                    {
                        return true;
                    }
                }
            }
            return false;
        };

        CHECK( usesRawDepth( "nearPoint = UnprojectPoint(x, y, 0.f);" ) );
        CHECK( usesRawDepth( "const vec3 p = ViewSpacePos(vec2(a, b), 1.0, invProj);" ) );
        CHECK( usesRawDepth( "gl_Position = vec4(1.0, -1.0, 0.0, 1.0);" ) );
        CHECK( usesRawDepth( "if (texture(texDepth, uv).r >= 0.99999f) {" ) );
        CHECK_FALSE( usesRawDepth( "nearPoint = UnprojectPoint(x, y, DEPTH_NEAR);" ) );
        CHECK_FALSE( usesRawDepth( "const vec3 p = ViewSpacePos(vec2(a, 0.f), depth, invProj);" ) );
        CHECK_FALSE( usesRawDepth( "gl_Position = vec4(inVertexData, 1.f);" ) );

        const ResourcePath shaderRoot{ "Assets/Shaders/glsl" };
        vector<DirectoryEntry> entries;
        REQUIRE( listDirectory( shaderRoot, true, entries ) == FileError::NONE );

        size_t filesScanned = 0u;
        std::array<bool, auditedLines.size()> auditedLineSeen{};
        std::vector<std::string> violations;
        for ( const DirectoryEntry& entry : entries )
        {
            if ( entry._type != FileSystemEntryType::FILE )
            {
                continue;
            }
            std::string relativePath{ entry._path.string().c_str() };
            std::replace( relativePath.begin(), relativePath.end(), '\\', '/' );
            if ( relativePath == "common/depthConvention.cmn" )
            {
                continue;
            }

            const FileNameAndPath location = splitPathToNameAndLocation( shaderRoot / entry._path );
            std::string contents;
            REQUIRE( readFile( location._path, location._fileName.c_str(), FileType::TEXT, contents ) == FileError::NONE );
            ++filesScanned;

            size_t lineNumber = 0u;
            size_t lineStart = 0u;
            while ( lineStart < contents.size() )
            {
                size_t lineEnd = contents.find( '\n', lineStart );
                if ( lineEnd == std::string::npos )
                {
                    lineEnd = contents.size();
                }
                ++lineNumber;
                const std::string_view line = trim( std::string_view{ contents }.substr( lineStart, lineEnd - lineStart ) );
                lineStart = lineEnd + 1u;
                if ( !usesRawDepth( line ) )
                {
                    continue;
                }

                bool audited = false;
                for ( size_t i = 0u; i < auditedLines.size(); ++i )
                {
                    if ( relativePath == auditedLines[i]._file && line.find( auditedLines[i]._code ) != std::string_view::npos )
                    {
                        auditedLineSeen[i] = true;
                        audited = true;
                        break;
                    }
                }
                if ( !audited )
                {
                    violations.push_back( relativePath + ":" + std::to_string( lineNumber ) + ": " + std::string{ line } );
                }
            }
        }

        CHECK( filesScanned > 80u );
        for ( const std::string& violation : violations )
        {
            FAIL_CHECK( "Depth expression outside depthConvention.cmn and the audited list: " << violation );
        }
        for ( size_t i = 0u; i < auditedLines.size(); ++i )
        {
            INFO( "Audited line no longer present; remove it from the list: " << auditedLines[i]._file << ": " << auditedLines[i]._code );
            CHECK( auditedLineSeen[i] );
        }
    }
}
