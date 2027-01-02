// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/LightPoolTestAccess.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"
#include "Utility/Headers/XMLNode.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Core/Headers/Configuration.h"
#include "Geometry/Material/Headers/Material.h"
#include "Core/Headers/WindowManager.h"
#include "Core/Headers/RingBuffer.h"
#include "GUI/Headers/FontVertexFormat.h"
#include "Dynamics/Entities/Particles/Headers/ParticleEmitter.h"
#include "ECS/Components/Headers/SelectionComponent.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glDescriptorUpdate.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glResources.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glStateTracker.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glTextureBindQueue.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/VKWrapper.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkDescriptorState.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkInitializers.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkResources.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkSwapChain.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkToolProperties.h"
#include "Platform/Video/RenderBackend/Vulkan/Buffers/Headers/vkBufferImpl.h"
#include "Platform/Video/RenderBackend/Vulkan/Buffers/Headers/vkRenderTarget.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Shaders/Headers/GLSLToSPIRV.h"
#include "Platform/Video/Shaders/Headers/SampledImageResolver.h"
#include "Platform/Video/Shaders/Headers/ShaderDataUploader.h"
#include "Platform/Video/RenderBackend/Vulkan/Textures/Headers/vkTexture.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkDevice.h"
#include "Platform/Video/Headers/CommandBuffer.h"
#include "Platform/Video/Headers/DepthConvention.h"
#include "Platform/Video/Headers/CommandBufferPool.h"
#include "Platform/Video/Headers/BlurPass.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXShaderData.h"
#include "Platform/Video/Headers/UniformDataSnapshots.h"
#include "Platform/Video/Headers/OcclusionCullDispatch.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Video/Headers/ResolvedBindingCache.h"
#include "Platform/Video/Headers/fontstash.h"
#include "Rendering/PostFX/CustomOperators/Headers/GodRaysPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/SSAOState.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/PostFX/Headers/PreRenderOperator.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Lighting/Headers/LightingFrame.h"
#include "Rendering/Lighting/Headers/ShadowCasterBounds.h"
#include "Rendering/Lighting/Headers/VolumetricScattering.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/RenderPass/Headers/NodeBufferedData.h"
#include "Rendering/RenderPass/Headers/PlanarReflector.h"
#include "Rendering/RenderPass/Headers/RenderPassExecutor.h"
#include "Rendering/RenderPass/Headers/RenderQueue.h"
#include "Rendering/RenderPass/Headers/RenderBin.h"
#include "Environment/Sky/Headers/Sun.h"
#include "Environment/Vegetation/Headers/VegetationDescriptor.h"
#include "../../../Assets/Shaders/glsl/common/ssaoResampling.cmn"
#include "../../../Assets/Shaders/glsl/common/hizConservative.cmn"
#include "../../../Assets/Shaders/glsl/common/hizDispatchIndex.cmn"
#include "../../../Assets/Shaders/glsl/common/transparentCoverage.cmn"
#include "../../../Assets/Shaders/glsl/common/godRays.cmn"

#include <bit>

namespace Divide
{
    namespace Attorney
    {
        class RenderingCompOITTestAccess
        {
        public:
            static RTBlendStates BlendStates()
            {
                RTBlendStates states{};
                RenderingComponent::ConfigureOITBlendStates( states );
                return states;
            }
        };
    }

    TEST_CASE( "The sun fades at the horizon", "[renderer][shadow][god_rays][volumetric_scattering][render_smoke]" )
    {
        const float3 down{ 0.f, -1.f, 0.f };
        const float3 horizontal{ 0.f, 0.f, -1.f };
        const auto altitude = []( const F32 degrees )
        {
            return Angle::to_RADIANS( Angle::DEGREES_F{ degrees } );
        };

        CHECK( Sun::LightVisibility( altitude( 30.f ), down ) == 1.f );
        CHECK( Sun::LightVisibility( altitude( -30.f ), down ) == 0.f );
        CHECK( Sun::LightVisibility( altitude( 0.f ), down ) == 0.f );
        CHECK( Sun::LightVisibility( altitude( 30.f ), horizontal ) == 0.f );
        CHECK( Sun::LightVisibility( altitude( 30.f ), -down ) == 0.f );

        const auto oneDegree = altitude( 1.f );
        const float3 grazing{ 0.f, -std::sin( oneDegree.value ), -std::cos( oneDegree.value ) };
        CHECK( Sun::LightVisibility( oneDegree, down ) == Catch::Approx( 0.5f ).margin( 0.001f ) );
        CHECK( Sun::LightVisibility( altitude( 30.f ), grazing ) == Catch::Approx( 0.5f ).margin( 0.001f ) );
        CHECK( Sun::LightVisibility( oneDegree, grazing ) == Catch::Approx( 0.5f ).margin( 0.001f ) );

        CHECK( Sun::AmbientShare( altitude( 30.f ), down ) == 1.f );
        CHECK( Sun::AmbientShare( altitude( 0.f ), down ) == 0.f );
        F32 previous = Sun::AmbientShare( altitude( Config::DayNight::AMBIENT_FADE_START_DEGREES ), down );
        CHECK( previous == Catch::Approx( 1.f ) );
        for ( F32 degrees = Config::DayNight::AMBIENT_FADE_START_DEGREES - 0.5f; degrees >= 0.f; degrees -= 0.5f )
        {
            const F32 share = Sun::AmbientShare( altitude( degrees ), down );
            CHECK( share < previous );
            CHECK( previous - share < 0.15f );
            previous = share;
        }
    }

    TEST_CASE( "A lighting frame modulates only the selected light and never compounds the fade", "[renderer][shadow][god_rays][volumetric_scattering][render_smoke]" )
    {
        constexpr I64 selected = 41;
        constexpr I64 other = 42;
        LightingFrame frame{};
        CHECK( frame.resolve( selected, 8.f )._intensity == 8.f );

        frame._modulatedLightGUID = selected;
        frame._intensityScale = 0.25f;
        const LightingFrame previous = frame;
        CHECK( frame.resolve( selected, 8.f )._intensity == 2.f );
        CHECK( frame.resolve( selected, 8.f )._visible );
        CHECK( frame.resolve( other, 8.f )._intensity == 8.f );

        frame._intensityScale = 0.f;
        CHECK_FALSE( frame.resolve( selected, 8.f )._visible );
        CHECK( frame.resolve( selected, 8.f )._intensity == 0.f );
        CHECK( frame.resolve( other, 8.f )._visible );
        CHECK( frame.resolve( other, 0.f )._visible );
        CHECK( previous.resolve( selected, 8.f )._intensity == 2.f );

        frame = {};
        CHECK( frame.resolve( selected, 8.f )._visible );
        CHECK( frame.resolve( selected, 8.f )._intensity == 8.f );
    }

    TEST_CASE( "God rays project directional lights to screen UV", "[postfx][god_rays]" )
    {
        const mat4<F32> view = Camera::LookAt( float3{ 0.f, 0.f, 0.f }, float3{ 0.f, 0.f, -1.f }, float3{ 0.f, 1.f, 0.f } );
        const mat4<F32> projection = Camera::Perspective( 60.f, 16.f / 9.f, 0.1f, 1000.f );
        // ProjectLightToScreen takes the light's travel direction, so pass the negated direction toward the light.
        const auto project = [&]( const float3& towardLight, float2& uv )
        {
            return GodRays::ProjectLightToScreen( -towardLight, view, projection, uv );
        };
        const auto towardAtAngle = []( const F32 degrees, const bool vertical )
        {
            const F32 radians = degrees * M_PI_f / 180.f;
            return vertical ? float3{ 0.f, std::sin( radians ), -std::cos( radians ) }
                            : float3{ std::sin( radians ), 0.f, -std::cos( radians ) };
        };

        float2 uv{};
        SECTION( "a light straight ahead lands at the screen centre" )
        {
            REQUIRE( project( float3{ 0.f, 0.f, -1.f }, uv ) );
            CHECK( uv.x == Catch::Approx( 0.5f ).margin( 1e-5f ) );
            CHECK( uv.y == Catch::Approx( 0.5f ).margin( 1e-5f ) );
        }
        SECTION( "a light behind the camera is rejected" )
        {
            CHECK_FALSE( project( float3{ 0.f, 0.f, 1.f }, uv ) );
            CHECK_FALSE( project( float3{ 1.f, 0.f, 0.f }, uv ) );
        }
        SECTION( "a light above the view axis projects to the upper half" )
        {
            REQUIRE( project( towardAtAngle( 10.f, true ), uv ) );
            CHECK( uv.x == Catch::Approx( 0.5f ).margin( 1e-5f ) );
            CHECK( uv.y > 0.5f );
        }
        SECTION( "lights just past the screen edge stay inside the overscan band" )
        {
            // The horizontal half-FoV is about 45.7 degrees at 60 degrees vertical and 16:9.
            REQUIRE( project( towardAtAngle( 50.f, false ), uv ) );
            CHECK( uv.x > 1.f );
            CHECK( uv.x < 1.25f );
        }
        SECTION( "lights far outside the screen are rejected" )
        {
            CHECK_FALSE( project( towardAtAngle( 75.f, false ), uv ) );
            CHECK_FALSE( project( towardAtAngle( -75.f, false ), uv ) );
            CHECK_FALSE( project( towardAtAngle( 60.f, true ), uv ) );
        }
    }

    TEST_CASE( "God rays sun halo scales with the sky's sun disc size", "[postfx][god_rays]" )
    {
        const F32 projectionScaleY = 1.f / std::tan( M_PI_f / 6.f );
        const F32 defaultRadius = GodRays::SunHaloScreenRadius( 1.f, projectionScaleY );

        CHECK( defaultRadius > 0.f );
        CHECK( GodRays::SunHaloScreenRadius( 0.f, projectionScaleY ) == 0.f );
        CHECK( GodRays::SunHaloScreenRadius( 2.f, projectionScaleY ) > defaultRadius );
        // A wider field of view (smaller Y scale) shrinks the halo on screen in proportion.
        CHECK( GodRays::SunHaloScreenRadius( 1.f, projectionScaleY * 0.5f ) == Catch::Approx( 0.5f * defaultRadius ) );
        // The halo angle is capped, so the editor's maximum disc size stays finite.
        const F32 largestRadius = GodRays::SunHaloScreenRadius( 15.f, projectionScaleY );
        CHECK( std::isfinite( largestRadius ) );
        CHECK( largestRadius > defaultRadius );
        CHECK( GodRays::SunHaloScreenRadius( 30.f, projectionScaleY ) == largestRadius );
    }

    TEST_CASE( "God rays emitter falloff peaks at the light and vanishes at the halo radius", "[postfx][god_rays][shader]" )
    {
        using std::max;
        using std::min;

        constexpr F32 radius = 0.25f;
        CHECK( GOD_RAYS_SUN_FALLOFF( 0.f, radius ) == Catch::Approx( 1.f ) );
        CHECK( GOD_RAYS_SUN_FALLOFF( radius * 0.5f, radius ) == Catch::Approx( 0.25f ) );
        CHECK( GOD_RAYS_SUN_FALLOFF( radius, radius ) == 0.f );
        CHECK( GOD_RAYS_SUN_FALLOFF( radius * 3.f, radius ) == 0.f );
        CHECK( GOD_RAYS_SUN_FALLOFF( 0.1f, 0.f ) == 0.f );

        F32 previous = GOD_RAYS_SUN_FALLOFF( 0.f, radius );
        for ( U8 step = 1u; step <= 16u; ++step )
        {
            const F32 current = GOD_RAYS_SUN_FALLOFF( radius * to_F32( step ) / 16.f, radius );
            CHECK( current <= previous );
            previous = current;
        }
    }

    TEST_CASE( "OIT packs multiplicative revealage beside additive normals", "[render_smoke][oit]" )
    {
        const RTBlendStates states = Attorney::RenderingCompOITTestAccess::BlendStates();
        const auto& packed = states._settings[to_base( GFXDevice::ScreenTargets::NORMALS )];
        REQUIRE( packed.enabled() );
        CHECK( packed.blendSrc() == BlendProperty::ONE );
        CHECK( packed.blendDest() == BlendProperty::ONE );
        CHECK( packed.blendOp() == BlendOperation::ADD );
        CHECK( packed.blendSrcAlpha() == BlendProperty::ZERO );
        CHECK( packed.blendDestAlpha() == BlendProperty::INV_SRC_ALPHA );
        CHECK( packed.blendOpAlpha() == BlendOperation::ADD );
        CHECK_FALSE( states._settings[to_base( GFXDevice::ScreenTargets::REVEALAGE )].enabled() );

        const auto& accumulation = states._settings[to_base( GFXDevice::ScreenTargets::ACCUMULATION )];
        CHECK( accumulation.enabled() );
        CHECK( accumulation.blendSrc() == BlendProperty::ONE );
        CHECK( accumulation.blendDest() == BlendProperty::ONE );
        CHECK( accumulation.blendOp() == BlendOperation::ADD );
        const auto& modulate = states._settings[to_base( GFXDevice::ScreenTargets::MODULATE )];
        CHECK( modulate.enabled() );
        CHECK( modulate.blendSrc() == BlendProperty::ZERO );
        CHECK( modulate.blendDest() == BlendProperty::INV_SRC_COLOR );
        CHECK( modulate.blendOp() == BlendOperation::ADD );
        CHECK( modulate.blendSrcAlpha() == BlendProperty::ZERO );
        CHECK( modulate.blendDestAlpha() == BlendProperty::ONE );
        CHECK( modulate.blendOpAlpha() == BlendOperation::ADD );
    }

    TEST_CASE( "Node preparation claims are independent per component and data type", "[renderer][threading][node_preparation]" )
    {
        NodePreparationState first;
        NodePreparationState second;
        for ( const U64 epoch : { U64_ONE, U64{2u}, U64{3u}, U64_MAX } )
        {
            CHECK( first.claim( TRANSFORM_IDX, epoch ) );
            CHECK_FALSE( first.claim( TRANSFORM_IDX, epoch ) );
            CHECK( first.claim( MATERIAL_IDX, epoch ) );
            CHECK_FALSE( first.claim( MATERIAL_IDX, epoch ) );
            CHECK( second.claim( MATERIAL_IDX, epoch ) );
            CHECK( second.claim( TRANSFORM_IDX, epoch ) );
        }
    }

    TEST_CASE( "Node preparation has no visible-node index capacity or recycled-slot state", "[renderer][threading][node_preparation]" )
    {
        constexpr size_t nodeCount = 8192u + 65u;
        auto nodes = std::make_unique<std::array<NodePreparationState, nodeCount>>();
        for ( size_t i = 0u; i < nodeCount; ++i )
        {
            REQUIRE( (*nodes)[i].claim( TRANSFORM_IDX, 1u ) );
            REQUIRE( (*nodes)[i].claim( MATERIAL_IDX, 1u ) );
        }
        for ( size_t i = 0u; i < nodeCount; ++i )
        {
            REQUIRE_FALSE( (*nodes)[i].claim( TRANSFORM_IDX, 1u ) );
            REQUIRE_FALSE( (*nodes)[i].claim( MATERIAL_IDX, 1u ) );
            REQUIRE( (*nodes)[i].claim( TRANSFORM_IDX, 2u ) );
        }

        NodePreparationState replacement;
        CHECK( replacement.claim( TRANSFORM_IDX, 2u ) );
        CHECK( replacement.claim( MATERIAL_IDX, 2u ) );
    }

    TEST_CASE( "Concurrent render views claim each node preparation exactly once per player pass", "[renderer][threading][node_preparation]" )
    {
        constexpr size_t nodeCount = 129u;
        constexpr size_t threadCount = 8u;
        std::array<NodePreparationState, nodeCount> nodes{};
        std::array<std::array<std::atomic<U32>, 2u>, nodeCount> claims{};
        for ( U64 epoch = 1u; epoch <= 4u; ++epoch )
        {
            std::atomic_size_t ready{0u};
            std::atomic_bool start{false};
            std::array<std::thread, threadCount> workers;
            for ( size_t worker = 0u; worker < threadCount; ++worker )
            {
                workers[worker] = std::thread( [&, worker]
                {
                    ready.fetch_add( 1u );
                    while ( !start.load() )
                    {
                        std::this_thread::yield();
                    }
                    for ( size_t i = 0u; i < nodeCount * 4u; ++i )
                    {
                        const size_t node = (i + worker * 17u) % nodeCount;
                        for ( const U8 dataType : { TRANSFORM_IDX, MATERIAL_IDX } )
                        {
                            if ( nodes[node].claim( dataType, epoch ) )
                            {
                                claims[node][dataType].fetch_add( 1u, std::memory_order_relaxed );
                            }
                        }
                    }
                } );
            }
            while ( ready.load() != threadCount )
            {
                std::this_thread::yield();
            }
            start.store( true );
            for ( std::thread& worker : workers )
            {
                worker.join();
            }
            for ( const auto& nodeClaims : claims )
            {
                CHECK( nodeClaims[TRANSFORM_IDX].load() == epoch );
                CHECK( nodeClaims[MATERIAL_IDX].load() == epoch );
            }
        }
    }

    TEST_CASE( "Resolved binding cache validates exact keys after direct-map collisions", "[renderer][bindings]" )
    {
        ResolvedBindingCache<U32, 4u> cache;
        U32 value = 0u;
        CHECK_FALSE( cache.Find( 0u, 0u, value ) );

        U64 firstRevision = 1u;
        U64 secondRevision = 2u;
        while ( ResolvedBindingCache<U32, 4u>::IndexFor( firstRevision, 3u ) !=
                ResolvedBindingCache<U32, 4u>::IndexFor( secondRevision, 3u ) )
        {
            ++secondRevision;
        }

        cache.Store( firstRevision, 3u, 17u );
        REQUIRE( cache.Find( firstRevision, 3u, value ) );
        CHECK( value == 17u );
        cache.Store( secondRevision, 3u, 29u );
        REQUIRE( cache.Find( secondRevision, 3u, value ) );
        CHECK( value == 29u );
        CHECK_FALSE( cache.Find( firstRevision, 3u, value ) );

        cache.Store( firstRevision, 4u, 41u );
        REQUIRE( cache.Find( firstRevision, 4u, value ) );
        CHECK( value == 41u );
        CHECK( cache.StorageBytes() >= sizeof( U32 ) * 4u );
        cache.Clear();
        CHECK_FALSE( cache.Find( firstRevision, 4u, value ) );
    }

    TEST_CASE( "Immutable resource commands compose overrides without mutating their base", "[renderer][bindings][render_smoke]" )
    {
        DescriptorSet base{};
        ImageView image{};
        image._targetType = TextureType::TEXTURE_2D_ARRAY;
        Set( AddBinding( base, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        GFX::BindShaderResourcesCommand first{};
        first._usage = DescriptorSetUsage::PER_DRAW;
        first._resources = CreateResourceBindings( base, {} );
        REQUIRE( first._resources != nullptr );
        GFX::BindShaderResourcesCommand second = first;
        image._subRange._mipLevels._offset = 2u;
        Set( AddBinding( second._set, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        Set( AddBinding( second._set, PerDrawSlot::TEX_10, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        const DescriptorSet composed = GFX::EffectiveBindings( second );
        CHECK( composed._bindingCount == 2u );
        CHECK( composed._bindings[0]._data._sampledImage._image == image );
        CHECK( GFX::EffectiveBindings( first )._bindingCount == 1u );
        CHECK( first._resources->_bindings._bindings[0]._data._sampledImage._image._subRange._mipLevels._offset == 0u );
        CHECK_FALSE( GFX::SameBindings( first, second ) );
        GFX::BindShaderResourcesCommand raw{};
        raw._usage = DescriptorSetUsage::PER_DRAW;
        raw._set = composed;
        CHECK( GFX::SameBindings( raw, second ) );
        raw._usage = DescriptorSetUsage::PER_PASS;
        CHECK_FALSE( GFX::SameBindings( raw, second ) );
    }

    TEST_CASE( "Bind commands compare composed bindings by slot without false matches", "[renderer][bindings]" )
    {
        ImageView image{};
        image._targetType = TextureType::TEXTURE_2D_ARRAY;
        ImageView otherImage = image;
        otherImage._subRange._mipLevels._offset = 3u;

        DescriptorSet base{};
        Set( AddBinding( base, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        Set( AddBinding( base, PerDrawSlot::TEX_4, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );

        const auto makeCommand = [&]( const DescriptorSet& bindings )
        {
            GFX::BindShaderResourcesCommand cmd{};
            cmd._usage = DescriptorSetUsage::PER_DRAW;
            cmd._resources = CreateResourceBindings( bindings, {} );
            REQUIRE( cmd._resources != nullptr );
            return cmd;
        };

        const GFX::BindShaderResourcesCommand first = makeCommand( base );
        const GFX::BindShaderResourcesCommand samePublishedTwice = makeCommand( base );
        REQUIRE( first._resources != samePublishedTwice._resources );
        CHECK( GFX::SameBindings( first, samePublishedTwice ) );

        GFX::BindShaderResourcesCommand identicalOverride = samePublishedTwice;
        Set( AddBinding( identicalOverride._set, PerDrawSlot::TEX_4, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        CHECK( GFX::SameBindings( first, identicalOverride ) );

        DescriptorSet reordered{};
        Set( AddBinding( reordered, PerDrawSlot::TEX_4, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        Set( AddBinding( reordered, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        CHECK( GFX::SameBindings( first, makeCommand( reordered ) ) );

        GFX::BindShaderResourcesCommand differentImage = samePublishedTwice;
        Set( AddBinding( differentImage._set, PerDrawSlot::TEX_4, ShaderStageVisibility::FRAGMENT )._data, otherImage, SamplerDescriptor{} );
        CHECK_FALSE( GFX::SameBindings( first, differentImage ) );

        GFX::BindShaderResourcesCommand differentVisibility = samePublishedTwice;
        Set( AddBinding( differentVisibility._set, PerDrawSlot::TEX_0, ShaderStageVisibility::ALL_DRAW )._data, image, SamplerDescriptor{} );
        CHECK_FALSE( GFX::SameBindings( first, differentVisibility ) );

        GFX::BindShaderResourcesCommand extraSlot = samePublishedTwice;
        Set( AddBinding( extraSlot._set, PerDrawSlot::TEX_7, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        CHECK_FALSE( GFX::SameBindings( first, extraSlot ) );
        CHECK_FALSE( GFX::SameBindings( extraSlot, first ) );

        DescriptorSet fewer{};
        Set( AddBinding( fewer, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        CHECK_FALSE( GFX::SameBindings( first, makeCommand( fewer ) ) );

        DescriptorSet movedSlot{};
        Set( AddBinding( movedSlot, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        Set( AddBinding( movedSlot, PerDrawSlot::TEX_5, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        CHECK_FALSE( GFX::SameBindings( first, makeCommand( movedSlot ) ) );

        GFX::BindShaderResourcesCommand raw{};
        raw._usage = DescriptorSetUsage::PER_DRAW;
        raw._set = base;
        CHECK( GFX::SameBindings( raw, first ) );
        raw._set._bindingCount = 1u;
        CHECK_FALSE( GFX::SameBindings( raw, first ) );
    }

    TEST_CASE( "Merged resource slots retain their own immutable revision", "[renderer][bindings][render_smoke]" )
    {
        DescriptorSet bindings{};
        ImageView image{};
        image._targetType = TextureType::TEXTURE_2D_ARRAY;
        Set( AddBinding( bindings, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        GFXDevice::GFXDescriptorSet merged{};
        const U64 liveBefore = GetResourceBindingStorageStats()._live;
        {
            GFX::BindShaderResourcesCommand command{};
            command._usage = DescriptorSetUsage::PER_DRAW;
            command._resources = CreateResourceBindings( bindings, {} );
            const U64 materialRevision = command._resources->_revision;
            merged.update( command );
            GFX::BindShaderResourcesCommand partial{};
            partial._usage = DescriptorSetUsage::PER_DRAW;
            image._subRange._mipLevels._offset = 1u;
            Set( AddBinding( partial._set, PerDrawSlot::TEX_10, ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
            merged.update( partial );
            CHECK( merged.impl()._bindingCount == 2u );
            CHECK( merged.stableBindingRevisions()[to_base( PerDrawSlot::TEX_0 )] == materialRevision );
            CHECK( merged.stableBindingRevisions()[to_base( PerDrawSlot::TEX_10 )] == 0u );
            CHECK( GetResourceBindingStorageStats()._live == liveBefore + 1u );
        }
        CHECK( GetResourceBindingStorageStats()._live == liveBefore + 1u );
        merged.clear();
        CHECK( GetResourceBindingStorageStats()._live == liveBefore );
    }

    TEST_CASE( "Command pools release immutable bindings while retaining reusable buffers", "[renderer][bindings][render_smoke]" )
    {
        const U64 liveBefore = GetResourceBindingStorageStats()._live;
        {
            GFX::CommandBufferPool pool{ 1u };
            const auto populate = [&]
            {
                auto handle = pool.allocateBuffer( "Retained bindings", 32u );
                auto* command = pool.get( handle )->add<GFX::BindShaderResourcesCommand>();
                command->_resources = CreateResourceBindings( DescriptorSet{}, {} );
                return handle;
            };
            auto handle = populate();
            auto* buffer = pool.get( handle );
            pool.deallocateBuffer( handle );
            CHECK( GetResourceBindingStorageStats()._live == liveBefore );
            handle = populate();
            CHECK( pool.get( handle ) == buffer );
            pool.reset();
            CHECK( GetResourceBindingStorageStats()._live == liveBefore );
            handle = populate();
            CHECK( pool.get( handle ) == buffer );
            CHECK( GetResourceBindingStorageStats()._live == liveBefore + 1u );
        }
        CHECK( GetResourceBindingStorageStats()._live == liveBefore );
    }

    TEST_CASE( "Command buffer handles stay valid while the pool grows and go stale once returned", "[renderer][command_buffer]" )
    {
        constexpr U32 BUFFER_COUNT = 100u;

        GFX::CommandBufferPool pool{ 4u };
        vector<Handle<GFX::CommandBuffer>> handles;
        vector<GFX::CommandBuffer*> buffers;
        const auto checkAllocations = [&pool, &handles, &buffers]( const U32 count )
        {
            handles.clear();
            buffers.clear();
            for ( U32 i = 0u; i < count; ++i )
            {
                handles.push_back( pool.allocateBuffer( "Pool growth", 1u ) );
                buffers.push_back( pool.get( handles.back() ) );
                REQUIRE( buffers.back() != nullptr );
            }
            for ( U32 i = 0u; i < count; ++i )
            {
                CHECK( pool.get( handles[i] ) == buffers[i] );
            }
            // No two handles share a buffer.
            std::sort( buffers.begin(), buffers.end() );
            CHECK( std::adjacent_find( buffers.begin(), buffers.end() ) == buffers.end() );
        };
        checkAllocations( BUFFER_COUNT );

        const Handle<GFX::CommandBuffer> returned = handles[50];
        pool.deallocateBuffer( handles[50] );
        CHECK( handles[50] == INVALID_HANDLE<GFX::CommandBuffer> );
        CHECK( pool.get( returned ) == nullptr );
        CHECK( pool.get( INVALID_HANDLE<GFX::CommandBuffer> ) == nullptr );

        // Returning a stale handle must not free the buffer that uses its slot now.
        const Handle<GFX::CommandBuffer> current = pool.allocateBuffer( "Reused slot", 1u );
        REQUIRE( current._index == returned._index );
        CHECK( pool.get( current ) != nullptr );
        Handle<GFX::CommandBuffer> stale = returned;
        pool.deallocateBuffer( stale );
        CHECK( pool.get( current ) != nullptr );
        CHECK( pool.get( returned ) == nullptr );

        // A reset takes back every buffer, whether or not it was returned, and hands each one out only once afterwards.
        const Handle<GFX::CommandBuffer> kept = handles[0];
        pool.reset();
        CHECK( pool.get( current ) == nullptr );
        CHECK( pool.get( kept ) == nullptr );
        checkAllocations( BUFFER_COUNT * 2u );
        CHECK( pool.get( current ) == nullptr );
        CHECK( pool.get( kept ) == nullptr );
    }

    TEST_CASE( "Returning a stale command buffer handle after its generation wraps frees nothing", "[renderer][command_buffer]" )
    {
        constexpr U32 GENERATION_COUNT = 256u;

        // The only slot, so every cycle reuses it and its generation is back at the stale handle's after the last one.
        GFX::CommandBufferPool pool{ 1u };
        Handle<GFX::CommandBuffer> stale = INVALID_HANDLE<GFX::CommandBuffer>;
        for ( U32 i = 0u; i < GENERATION_COUNT; ++i )
        {
            Handle<GFX::CommandBuffer> handle = pool.allocateBuffer( "Generation wrap", 1u );
            REQUIRE( handle._index == 0u );
            REQUIRE( handle._generation == i );
            if ( i == 0u )
            {
                stale = handle;
            }
            pool.deallocateBuffer( handle );
        }

        const Handle<GFX::CommandBuffer> staleCopy = stale;
        CHECK( pool.get( staleCopy ) == nullptr );
        pool.deallocateBuffer( stale );
        CHECK( stale == INVALID_HANDLE<GFX::CommandBuffer> );

        Handle<GFX::CommandBuffer> first  = pool.allocateBuffer( "First live buffer", 1u );
        Handle<GFX::CommandBuffer> second = pool.allocateBuffer( "Second live buffer", 1u );

        const GFX::CommandBuffer* firstBuffer  = pool.get( first );
        const GFX::CommandBuffer* secondBuffer = pool.get( second );
        REQUIRE( firstBuffer != nullptr );
        REQUIRE( secondBuffer != nullptr );
        CHECK( first != second );
        CHECK( firstBuffer != secondBuffer );

        pool.deallocateBuffer( first );
        CHECK( pool.get( second ) == secondBuffer );
        pool.deallocateBuffer( second );
    }

    TEST_CASE( "Command buffer lookups stay correct while other threads allocate buffers", "[renderer][command_buffer][threading]" )
    {
        constexpr U32 WORKER_COUNT = 4u;
        constexpr U32 ROUNDS = 50u;
        constexpr U32 BUFFERS_PER_ROUND = 20u;

        GFX::CommandBufferPool pool{ 1u };
        std::atomic_uint errors{ 0u };
        std::array<std::thread, WORKER_COUNT> workers;
        for ( std::thread& worker : workers )
        {
            worker = std::thread( [&pool, &errors]
            {
                std::array<Handle<GFX::CommandBuffer>, BUFFERS_PER_ROUND> handles{};
                std::array<GFX::CommandBuffer*, BUFFERS_PER_ROUND> buffers{};
                for ( U32 round = 0u; round < ROUNDS; ++round )
                {
                    for ( U32 i = 0u; i < BUFFERS_PER_ROUND; ++i )
                    {
                        handles[i] = pool.allocateBuffer( "Threaded lookups", 1u );
                        buffers[i] = pool.get( handles[i] );
                    }
                    for ( U32 i = 0u; i < BUFFERS_PER_ROUND; ++i )
                    {
                        if ( buffers[i] == nullptr || pool.get( handles[i] ) != buffers[i] )
                        {
                            errors.fetch_add( 1u, std::memory_order_relaxed );
                        }
                        pool.deallocateBuffer( handles[i] );
                    }
                }
            } );
        }
        for ( std::thread& worker : workers )
        {
            worker.join();
        }

        CHECK( errors.load() == 0u );
    }

    TEST_CASE( "Binding diagnostics canonicalize effective tuples and stay bounded", "[renderer][bindings][render_smoke]" )
    {
        ResourceBindingMetrics metrics;
        DescriptorSet first{}, reordered{};
        ImageView image{};
        image._targetType = TextureType::TEXTURE_2D_ARRAY;
        for ( const U8 slot : { U8{ 0u }, U8{ 1u } } )
        {
            Set( AddBinding( first, ToPerDrawSlot( slot ), ShaderStageVisibility::FRAGMENT )._data, image, SamplerDescriptor{} );
        }
        reordered._bindingCount = 2u;
        reordered._bindings[0] = first._bindings[1];
        reordered._bindings[1] = first._bindings[0];
        metrics.beginFrame( false );
        metrics.observe( 1, 1u, first );
        CHECK( metrics.current()._drawSets == 0u );
        metrics.beginFrame( true );
        metrics.observe( 1, 1u, first );
        metrics.observe( 1, 1u, reordered );
        CHECK( metrics.current()._uniqueEffectiveSets == 1u );
        CHECK( metrics.current()._uniqueMaterialLayouts == 1u );
        metrics.observe( 2, 1u, first );
        CHECK( metrics.current()._uniqueEffectiveSets == 2u );
        CHECK( metrics.current()._uniqueMaterialLayouts == 2u );
        DescriptorSet collision = first;
        collision._bindings[0]._data._sampledImage._image._subRange._mipLevels._offset = 3u;
        metrics.observe( 1, 1u, collision );
        CHECK( metrics.current()._uniqueEffectiveSets == 3u );
        metrics.endFrame();
        metrics.beginFrame( true );
        CHECK( metrics.current()._storageGrowths == 0u );
        CHECK( metrics.previous()._drawSets == 4u );
        for ( size_t i = 0u; i < ResourceBindingMetrics::CAPACITY + 1u; ++i )
        {
            metrics.observe( to_I64( i ), 1u, first );
        }
        CHECK( metrics.current()._uniqueEffectiveSets == ResourceBindingMetrics::CAPACITY );
        CHECK( metrics.current()._effectiveOverflow == 1u );
        CHECK( metrics.current()._storageGrowths == 0u );
    }

    TEST_CASE( "Cube and paraboloid recording cameras are isolated across render stages", "[renderer][camera][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Camera::InitPool();
        SCOPE_EXIT { Camera::DestroyPool(); };

        for ( const Camera::UtilityCamera type : { Camera::UtilityCamera::CUBE, Camera::UtilityCamera::DUAL_PARABOLOID } )
        {
            std::array<Camera*, to_base( RenderStage::COUNT )> cameras{};
            for ( size_t stage = 0u; stage < cameras.size(); ++stage )
            {
                cameras[stage] = Camera::GetUtilityCamera( type, static_cast<RenderStage>(stage) );
                REQUIRE( cameras[stage] != nullptr );
                CHECK( cameras[stage] != Camera::GetUtilityCamera( type ) );
                for ( size_t other = 0u; other < stage; ++other )
                {
                    CHECK( cameras[stage] != cameras[other] );
                }
                const float3 eye{ to_F32( stage ) * 10.f, 2.f, 3.f };
                cameras[stage]->setProjection( 1.f, Angle::DEGREES_F( 90.f ), float2{ 0.1f, 100.f + to_F32( stage ) } );
                cameras[stage]->lookAt( eye, eye + WORLD_Z_NEG_AXIS );
                (void)cameras[stage]->updateLookAt();
            }
            for ( size_t stage = 0u; stage < cameras.size(); ++stage )
            {
                CHECK( cameras[stage]->snapshot()._eye == float3{ to_F32( stage ) * 10.f, 2.f, 3.f } );
                CHECK( cameras[stage]->snapshot()._zPlanes.max == Catch::Approx( 100.f + to_F32( stage ) ) );
                CHECK( Camera::GetUtilityCamera( type, static_cast<RenderStage>(stage) ) == cameras[stage] );
            }
        }
    }

    TEST_CASE( "Transparent coverage rejects invisible texels without clipping soft edges", "[renderer][vegetation][oit]" )
    {
        CHECK_FALSE( TRANSPARENT_HAS_COVERAGE( 0.f ) );
        CHECK_FALSE( TRANSPARENT_HAS_COVERAGE( -0.f ) );
        CHECK_FALSE( TRANSPARENT_HAS_COVERAGE( -0.1f ) );
        for ( const F32 alpha : { 0.000001f, 0.01f, 0.05f, 0.5f, 1.f } )
        {
            CHECK( TRANSPARENT_HAS_COVERAGE( alpha ) );
            CHECK( TRANSPARENT_HAS_COVERAGE( alpha * 0.05f ) );
            CHECK_FALSE( TRANSPARENT_HAS_COVERAGE( alpha * 0.f ) );
        }
    }

    TEST_CASE( "Grass placement uses selected terrain material channels", "[renderer][vegetation]" )
    {
        const std::array<GrassPlacementSample, 2u> grassSamples{ {
            { UColour4{ 180u, 90u, 255u, 255u }, 3u },
            { UColour4{ 255u, 255u, 255u, 120u }, 8u }
        } };
        const UColour4 grass = GrassPlacementColour( grassSamples );
        CHECK( grass.r == 180u );
        CHECK( grass.g == 90u );
        CHECK( grass.b == 0u );
        CHECK( grass.a == 120u );
        const std::array<GrassPlacementSample, 2u> bareSamples{ {
            { UColour4{ 0u, 0u, 255u, 255u }, 3u },
            { UColour4{ 255u, 255u, 255u, 0u }, 8u }
        } };
        CHECK( GrassPlacementColour( bareSamples ) == UColour4{ 0u, 0u, 0u, 0u } );
        const UColour4 single{ 20u, 30u, 40u, 50u };
        const std::array<GrassPlacementSample, 1u> singleSample{ { { single, 15u } } };
        CHECK( GrassPlacementColour( singleSample ) == single );
        const std::array<GrassPlacementSample, 2u> maskedOut{ { { single, 0u }, { UColour4{ 0u, 0u, 0u, 200u }, 8u } } };
        CHECK( GrassPlacementColour( maskedOut ).a == 200u );
    }

    TEST_CASE( "Grass placement takes the strongest selected value across any number of layers", "[renderer][vegetation]" )
    {
        CHECK( GrassPlacementColour( {} ) == UColour4{ 0u, 0u, 0u, 0u } );

        // One layer per channel, plus a layer that selects nothing and must never contribute.
        const std::array<GrassPlacementSample, 5u> layers{ {
            { UColour4{ 10u, 200u, 200u, 200u }, 1u },
            { UColour4{ 200u, 20u, 200u, 200u }, 2u },
            { UColour4{ 200u, 200u, 30u, 200u }, 4u },
            { UColour4{ 200u, 200u, 200u, 40u }, 8u },
            { UColour4{ 255u, 255u, 255u, 255u }, 0u }
        } };
        CHECK( GrassPlacementColour( layers ) == UColour4{ 10u, 20u, 30u, 40u } );

        // Overlapping masks keep the larger value regardless of layer order.
        const std::array<GrassPlacementSample, 3u> overlapping{ {
            { UColour4{ 50u, 0u, 0u, 0u }, 1u },
            { UColour4{ 90u, 0u, 0u, 0u }, 1u },
            { UColour4{ 70u, 0u, 0u, 0u }, 1u }
        } };
        CHECK( GrassPlacementColour( overlapping ).r == 90u );

        std::array<GrassPlacementSample, MAX_GRASS_MAP_LAYERS> full{};
        for ( size_t i = 0u; i < full.size(); ++i )
        {
            full[i] = { UColour4{ to_U8( i + 1u ), 0u, 0u, 0u }, 1u };
        }
        CHECK( GrassPlacementColour( full ).r == to_U8( MAX_GRASS_MAP_LAYERS ) );
    }

    using Attorney::LightPoolTestAccess;

    TEST_CASE( "View light buffer capacity grows geometrically within the upload limit", "[renderer][lighting][render_smoke]" )
    {
        constexpr U32 limit = Config::Lighting::MAX_ACTIVE_LIGHTS_PER_FRAME;
        CHECK( LightPoolTestAccess::LightBufferCapacity( 0u ) == 32u );
        CHECK( LightPoolTestAccess::LightBufferCapacity( 32u ) == 32u );
        CHECK( LightPoolTestAccess::LightBufferCapacity( 33u ) == 64u );
        for ( size_t count = 0u; count <= limit + 1u; ++count )
        {
            const U32 capacity = LightPoolTestAccess::LightBufferCapacity( count );
            CHECK( capacity >= std::min( count, size_t{ limit } ) );
            CHECK( capacity <= limit );
            CHECK( (capacity & (capacity - 1u)) == 0u );
        }
    }

    TEST_CASE( "Light uploads retain every view in preallocated contiguous storage", "[renderer][lighting][render_smoke]" )
    {
        LightPoolTestAccess::ViewLightDataList views;
        views.resize( 66u );
        const auto* storage = views.data();
        const size_t capacity = views.capacity();
        size_t usedCount = 0u;
        auto& first = LightPoolTestAccess::AcquireViewLightData( views, usedCount );
        first._properties.emplace_back()._position = float4{ 1.f, 2.f, 3.f, 4.f };
        first._lights.push_back( nullptr );
        first._scene._globalData = uint4{ 0u, 1u, 0u, 0u };
        auto& second = LightPoolTestAccess::AcquireViewLightData( views, usedCount );
        second._properties.emplace_back()._position = float4{ -3.f, -2.f, -1.f, 4.f };
        second._lights.push_back( nullptr );
        second._scene._globalData = uint4{ 1u, 0u, 0u, 0u };
        CHECK( &first != &second );
        CHECK( usedCount == 2u );
        CHECK( &second == &first + 1u );

        for ( size_t i = 0u; i < 64u; ++i )
        {
            auto& empty = LightPoolTestAccess::AcquireViewLightData( views, usedCount );
            CHECK( empty._properties.empty() );
            CHECK( empty._scene._globalData == uint4{ 0u } );
        }
        CHECK( first._properties.front()._position == float4{ 1.f, 2.f, 3.f, 4.f } );
        CHECK( second._properties.front()._position == float4{ -3.f, -2.f, -1.f, 4.f } );
        CHECK( first._scene._globalData == uint4{ 0u, 1u, 0u, 0u } );
        CHECK( second._scene._globalData == uint4{ 1u, 0u, 0u, 0u } );
        CHECK( views.data() == storage );
        CHECK( views.capacity() == capacity );

        const size_t highWater = views.size();
        const size_t firstCapacity = first._properties.capacity();
        usedCount = 0u;
        auto& reused = LightPoolTestAccess::AcquireViewLightData( views, usedCount );
        CHECK( &reused == &first );
        reused._properties.clear();
        reused._lights.clear();
        reused._scene._globalData = uint4{ 0u };
        CHECK( reused._properties.capacity() == firstCapacity );
        CHECK( views.size() == highWater );
        CHECK( usedCount == 1u );
        CHECK( second._properties.size() == 1u );
    }

    TEST_CASE( "Shadow indices are patched independently for every view light order", "[renderer][lighting][render_smoke]" )
    {
        struct TestLight
        {
            bool _castsShadows;
            I32 _index;
            [[nodiscard]] bool castsShadows() const noexcept { return _castsShadows; }
            [[nodiscard]] I32 shadowPropertyIndex() const noexcept { return _index; }
        };
        LightPoolTestAccess::ViewLightDataList views;
        views.resize( 2u );
        size_t usedCount = 0u;
        auto& first = LightPoolTestAccess::AcquireViewLightData( views, usedCount );
        auto& second = LightPoolTestAccess::AcquireViewLightData( views, usedCount );
        first._properties.resize( 2u );
        second._properties.resize( 2u );
        TestLight caster{ true, -1 };
        TestLight unshadowed{ false, 9 };
        const std::array firstLights{ &caster, &unshadowed };
        const std::array secondLights{ &unshadowed, &caster };
        caster._index = 3;
        CHECK( PatchLightShadowIndices( first._properties, firstLights ) );
        CHECK( PatchLightShadowIndices( second._properties, secondLights ) );
        CHECK( first._properties[0]._options.y == 3 );
        CHECK( first._properties[1]._options.y == -1 );
        CHECK( second._properties[0]._options.y == -1 );
        CHECK( second._properties[1]._options.y == 3 );
        caster._index = -1;
        CHECK_FALSE( PatchLightShadowIndices( first._properties, firstLights ) );
        CHECK( first._properties[0]._options.y == -1 );
        CHECK( second._properties[1]._options.y == 3 );
        const std::array<TestLight*, 0u> noLights{};
        first._properties.clear();
        CHECK_FALSE( PatchLightShadowIndices( first._properties, noLights ) );
    }

    namespace
    {
        template<typename T>
        struct PrefixedGPURecords
        {
            U8 _prefix = 0u;
            std::array<T, 2u> _records{};
        };

        [[nodiscard]] bool IsSimdAligned( const void* ptr )
        {
            return reinterpret_cast<uintptr_t>( ptr ) % alignof(float4) == 0u;
        }

        void SetTestSampledImageFallback( DescriptorSetBindingData& data, const Reflection::ImageEntry& image )
        {
            ImageView view{};
            view._targetType = image._textureType;
            SamplerDescriptor sampler{};
            if ( image._isDepth )
            {
                sampler._depthCompareFunc = ComparisonFunction::LEQUAL;
            }
            Set( data, view, sampler );
        }
    }

    TEST_CASE( "GPU records preserve SIMD alignment and shader layout", "[renderer][gpu_data][render_smoke]" )
    {
        STATIC_CHECK( alignof(TransformData) >= alignof(float4) );
        STATIC_CHECK( alignof(NodeMaterialData) >= alignof(float4) );
        STATIC_CHECK( alignof(NodeTransformData) >= alignof(float4) );
        STATIC_CHECK( alignof(GFXShaderData::CamData) >= alignof(mat4<F32>) );
        STATIC_CHECK( sizeof(TransformData) == 3u * sizeof(float4) );
        STATIC_CHECK( sizeof(NodeMaterialData) == 6u * sizeof(float4) );
        STATIC_CHECK( sizeof(NodeMaterialData) == 96u );
        STATIC_CHECK( sizeof(NodeTransformData) == 2u * sizeof(mat4<F32>) );
        STATIC_CHECK( sizeof(NodeTransformData) == 128u );
        STATIC_CHECK( sizeof(NodeIndirectionData) == 4u * sizeof(U32) );
        STATIC_CHECK( sizeof(NodeIndirectionData) == 16u );
        STATIC_CHECK( offsetof(NodeIndirectionData, _instanceDataOffset) == 2u * sizeof(U32) );
        STATIC_CHECK( sizeof(GFXShaderData::CamData) == 8u * sizeof(mat4<F32>) );
        STATIC_CHECK( sizeof(GFXShaderData::CamData) == 512u );
        STATIC_CHECK( offsetof(TransformData, _rotation) == 2u * sizeof(float4) );
        STATIC_CHECK( offsetof(NodeTransformData, _prevTransform) == sizeof(TransformData) );
        STATIC_CHECK( offsetof(NodeTransformData, _boundingSphere) == 2u * sizeof(TransformData) );
        STATIC_CHECK( offsetof(NodeTransformData, _data) == 2u * sizeof(TransformData) + sizeof(float4) );
        STATIC_CHECK( offsetof(NodeMaterialData, _emissiveAndParallax) == sizeof(float4) );
        STATIC_CHECK( offsetof(NodeMaterialData, _colourData) == 2u * sizeof(float4) );
        STATIC_CHECK( offsetof(NodeMaterialData, _data) == 3u * sizeof(float4) );
        STATIC_CHECK( offsetof(NodeMaterialData, _textureOperations) == 4u * sizeof(float4) );
        STATIC_CHECK( offsetof(NodeMaterialData, _textureOperations) == 64u );
        STATIC_CHECK( offsetof(NodeMaterialData, _factors) == 5u * sizeof(float4) );
        STATIC_CHECK( offsetof(NodeMaterialData, _factors) == 80u );
        STATIC_CHECK( offsetof(NodeTransformData, _boundingSphere) == 96u );
        STATIC_CHECK( offsetof(GFXShaderData::CamData, dvd_ViewPort) == 5u * sizeof(mat4<F32>) );
        STATIC_CHECK( offsetof(GFXShaderData::CamData, dvd_ViewPort) == 320u );
        STATIC_CHECK( offsetof(GFXShaderData::CamData, dvd_clipPlanes) == 5u * sizeof(mat4<F32>) + 4u * sizeof(float4) );
        STATIC_CHECK( offsetof(GFXShaderData::CamData, dvd_shadowSettings) == 7u * sizeof(mat4<F32>) - sizeof(int4) );
        STATIC_CHECK( offsetof(GFXShaderData::CamData, _paddingMatrix) == 7u * sizeof(mat4<F32>) );

        SECTION( "Prefixed node records and their arrays" )
        {
            alignas(float4) PrefixedGPURecords<NodeMaterialData> materials{};
            alignas(float4) PrefixedGPURecords<NodeTransformData> transforms{};
            for ( size_t i = 0u; i < materials._records.size(); ++i )
            {
                NodeMaterialData& material = materials._records[i];
                NodeTransformData& transform = transforms._records[i];
                REQUIRE( IsSimdAligned( &material._albedo ) );
                CHECK( IsSimdAligned( &material._emissiveAndParallax ) );
                CHECK( IsSimdAligned( &material._colourData ) );
                REQUIRE( IsSimdAligned( &transform._transform._position ) );
                CHECK( IsSimdAligned( &transform._prevTransform._rotation ) );
                CHECK( IsSimdAligned( &transform._boundingSphere ) );

                material._albedo.set( 1.f, 2.f, 3.f, 4.f );
                transform._transform._position.set( 5.f, 6.f, 7.f, 8.f );
                CHECK( material._albedo.a == 4.f );
                CHECK( transform._transform._position.w == 8.f );
            }
        }

        SECTION( "Fixed-vector overflow retains record alignment" )
        {
            fixed_vector<NodeMaterialData, 1u, true> materials{};
            fixed_vector<NodeTransformData, 1u, true> transforms{};
            materials.resize( 1u );
            transforms.resize( 1u );
            CHECK( IsSimdAligned( &materials[0]._albedo ) );
            CHECK( IsSimdAligned( &transforms[0]._transform._position ) );
            materials.resize( 2u );
            transforms.resize( 2u );
            for ( size_t i = 0u; i < materials.size(); ++i )
            {
                REQUIRE( IsSimdAligned( &materials[i]._albedo ) );
                REQUIRE( IsSimdAligned( &transforms[i]._transform._position ) );
                materials[i]._albedo.set( 1.f, 2.f, 3.f, 4.f );
                transforms[i]._transform._position.set( 5.f, 6.f, 7.f, 8.f );
                CHECK( materials[i]._albedo.a == 4.f );
                CHECK( transforms[i]._transform._position.w == 8.f );
            }
        }

        SECTION( "Prefixed camera records and their arrays" )
        {
            alignas(float4) PrefixedGPURecords<GFXShaderData::CamData> cameras{};
            for ( auto& camera : cameras._records )
            {
                CHECK( IsSimdAligned( &camera.dvd_ViewMatrix ) );
                REQUIRE( IsSimdAligned( &camera.dvd_ViewPort ) );
                CHECK( IsSimdAligned( &camera.dvd_clipPlanes[0] ) );
                camera.dvd_ViewPort.set( 1.f, 2.f, 3.f, 4.f );
                CHECK( camera.dvd_ViewPort.w == 4.f );
            }
        }
    }

    TEST_CASE( "Shadow GPU records preserve SIMD alignment and shader layout", "[renderer][gpu_data][shadows]" )
    {
        using Point = LightPoolTestAccess::PointShadowProperties;
        using Spot = LightPoolTestAccess::SpotShadowProperties;
        using CSM = CSMShadowProperties;
        using Shadow = LightPoolTestAccess::ShadowProperties;

        STATIC_CHECK( sizeof(float4) == 16u );
        STATIC_CHECK( sizeof(mat4<F32>) == 64u );
        STATIC_CHECK( alignof(Point) >= alignof(float4) );
        STATIC_CHECK( alignof(Spot) >= alignof(mat4<F32>) );
        STATIC_CHECK( alignof(CSM) >= alignof(mat4<F32>) );
        STATIC_CHECK( alignof(Shadow) >= alignof(mat4<F32>) );
        STATIC_CHECK( sizeof(Point) == 2u * sizeof(float4) );
        STATIC_CHECK( offsetof(Point, _position) == sizeof(float4) );
        STATIC_CHECK( sizeof(Spot) == 5u * sizeof(float4) + sizeof(mat4<F32>) );
        STATIC_CHECK( offsetof(Spot, _vpMatrix) == 2u * sizeof(float4) );
        STATIC_CHECK( offsetof(Spot, _scattering) == 6u * sizeof(float4) );
        STATIC_CHECK( offsetof(Spot, _direction) == 7u * sizeof(float4) );
        STATIC_CHECK( offsetof(Spot, _cone) == 8u * sizeof(float4) );
        // Mirrors CSMShadowProperties in shadowUtils.frag: details, softness, scattering, direction, positions, matrices.
        STATIC_CHECK( sizeof(CSM) == (4u + Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT) * sizeof(float4) +
                                     Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT * sizeof(mat4<F32>) );
        STATIC_CHECK( offsetof(CSM, _softness) == sizeof(float4) );
        STATIC_CHECK( offsetof(CSM, _scattering) == 2u * sizeof(float4) );
        STATIC_CHECK( offsetof(CSM, _direction) == 3u * sizeof(float4) );
        STATIC_CHECK( offsetof(CSM, _position) == 4u * sizeof(float4) );
        STATIC_CHECK( offsetof(CSM, _vpMatrix) == (4u + Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT) * sizeof(float4) );
        STATIC_CHECK( offsetof(Shadow, _cameraViewDepthRow) ==
                      Config::Lighting::MAX_SHADOW_CASTING_POINT_LIGHTS * sizeof(Point) +
                      Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS * sizeof(Spot) +
                      Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS * sizeof(CSM) );
        // Mirrors the end of dvd_ShadowBlock in shadowUtils.frag: one matrix per world AO level, then one vec4 per level, then spotlight scattering mask + padding.
        STATIC_CHECK( offsetof(Shadow, _worldAO) == offsetof(Shadow, _cameraViewDepthRow) + sizeof(float4) );
        STATIC_CHECK( offsetof(WorldAOLevelData, _viewProjection) == 0u );
        STATIC_CHECK( offsetof(WorldAOLevelData, _details) == Config::Lighting::WORLD_AO_LEVEL_COUNT * sizeof(mat4<F32>) );
        STATIC_CHECK( sizeof(WorldAOLevelData) == Config::Lighting::WORLD_AO_LEVEL_COUNT * (sizeof(mat4<F32>) + sizeof(float4)) );
        STATIC_CHECK( offsetof(Shadow, _scatteringSpotMask) == offsetof(Shadow, _worldAO) + sizeof(WorldAOLevelData) );
        STATIC_CHECK( sizeof(Shadow) == offsetof(Shadow, _scatteringSpotMask) + sizeof(uint4) );

        alignas(float4) PrefixedGPURecords<Shadow> shadows{};
        for ( auto& shadow : shadows._records )
        {
            CHECK( IsSimdAligned( &shadow._cameraViewDepthRow ) );
            CHECK( IsSimdAligned( &shadow._worldAO._viewProjection ) );
            CHECK( IsSimdAligned( &shadow._worldAO._details ) );
            for ( auto& point : shadow._pointLights )
            {
                CHECK( IsSimdAligned( &point._details ) );
                REQUIRE( IsSimdAligned( &point._position ) );
                point._position.set( 1.f, 2.f, 3.f, 4.f );
                CHECK( point._position.w == 4.f );
            }
            for ( const auto& spot : shadow._spotLights )
            {
                CHECK( IsSimdAligned( &spot._details ) );
                CHECK( IsSimdAligned( &spot._position ) );
                CHECK( IsSimdAligned( &spot._vpMatrix ) );
                CHECK( IsSimdAligned( &spot._scattering ) );
                CHECK( IsSimdAligned( &spot._direction ) );
                CHECK( IsSimdAligned( &spot._cone ) );
            }
            for ( const auto& csm : shadow._dirLights )
            {
                CHECK( IsSimdAligned( &csm._details ) );
                CHECK( IsSimdAligned( &csm._scattering ) );
                CHECK( IsSimdAligned( &csm._direction ) );
                for ( const auto& position : csm._position )
                {
                    CHECK( IsSimdAligned( &position ) );
                }
                for ( const auto& matrix : csm._vpMatrix )
                {
                    CHECK( IsSimdAligned( &matrix ) );
                }
            }
        }
    }

    TEST_CASE( "Vacated spot shadow slots stop contributing to scattering", "[renderer][lighting][volumetric]" )
    {
        LightPoolTestAccess::ShadowProperties shadow{};
        shadow._spotLights.back()._scattering = float4{ 1.f };
        shadow._scatteringSpotMask = 1u << (shadow._spotLights.size() - 1u);

        shadow.resetSpotScattering();
        CHECK( shadow._scatteringSpotMask == 0u );
        CHECK( shadow._spotLights.back()._scattering == VECTOR4_ZERO );
    }

    TEST_CASE( "Vacated directional shadow slots stop contributing to scattering", "[renderer][shadow][volumetric_scattering][render_smoke]" )
    {
        DirectionalShadowData data{};
        for ( CSMShadowProperties& slot : data )
        {
            slot._scattering = { 2.f, 1.f, 0.5f, 1.f };
        }
        CHECK( ShadowMap::writeDirectionalShadows( Configuration{}, {}, data ) == 0u );
        for ( const CSMShadowProperties& slot : data )
        {
            CHECK( slot._scattering == VECTOR4_ZERO );
        }
    }

    TEST_CASE( "Volumetric scattering only lights shadow slots that opt in", "[renderer][lighting][volumetric]" )
    {
        const FColour3 colour{ 1.f, 0.5f, 0.25f };

        const float4 lit = VolumetricScattering::LightScattering( true, colour, 2.f, 1.5f );
        CHECK( lit.x == Catch::Approx( 3.f ) );
        CHECK( lit.y == Catch::Approx( 1.5f ) );
        CHECK( lit.z == Catch::Approx( 0.75f ) );
        CHECK( lit.w == 1.f );

        CHECK( VolumetricScattering::LightScattering( false, colour, 2.f, 1.5f ) == VECTOR4_ZERO );
        CHECK( VolumetricScattering::LightScattering( true, colour, 2.f, 0.f ) == VECTOR4_ZERO );
        CHECK( VolumetricScattering::LightScattering( true, colour, 0.f, 1.f ) == VECTOR4_ZERO );
        CHECK( VolumetricScattering::LightScattering( true, FColour3{ 0.f }, 1.f, 1.f ) == VECTOR4_ZERO );
    }

    TEST_CASE( "Volumetric scattering marches only through a scene fog that draws", "[renderer][volumetric][fog]" )
    {
        CHECK( VolumetricScattering::FogIsMedium( float2{ 0.02f, 0.06f } ) );
        CHECK_FALSE( VolumetricScattering::FogIsMedium( VECTOR2_ZERO ) );
        CHECK_FALSE( VolumetricScattering::FogIsMedium( float2{ 0.f, 0.06f } ) );
        CHECK_FALSE( VolumetricScattering::FogIsMedium( float2{ 0.02f, 0.f } ) );
        // Both negative: the product is positive, but ApplyFog draws nothing, so there must be no medium either
        CHECK_FALSE( VolumetricScattering::FogIsMedium( float2{ -0.05f, -0.6f } ) );
    }

    TEST_CASE( "Volumetric scattering settings are clamped to supported ranges", "[renderer][volumetric]" )
    {
        Configuration::Rendering::PostFX::VolumetricScattering config{};
        config.maxDistance = -5.f;
        config.anisotropy = 2.f;
        config.intensity = -3.f;
        config.resolutionScale = 3u;
        config.sampleCount = 200u;

        const VolumetricScattering::Settings settings = VolumetricScattering::Sanitise( config );
        CHECK( settings.maxDistance == VolumetricScattering::MIN_MAX_DISTANCE );
        CHECK( settings.anisotropy == VolumetricScattering::MAX_ANISOTROPY );
        CHECK( settings.intensity == 0.f );
        CHECK( settings.resolutionScale == 4u );
        CHECK( settings.sampleCount == VolumetricScattering::MAX_SAMPLE_COUNT );

        config.sampleCount = 0u;
        config.anisotropy = -2.f;
        CHECK( VolumetricScattering::Sanitise( config ).sampleCount == VolumetricScattering::MIN_SAMPLE_COUNT );
        CHECK( VolumetricScattering::Sanitise( config ).anisotropy == -VolumetricScattering::MAX_ANISOTROPY );

        STATIC_CHECK( VolumetricScattering::SanitiseResolutionScale( 0u ) == 1u );
        STATIC_CHECK( VolumetricScattering::SanitiseResolutionScale( 1u ) == 1u );
        STATIC_CHECK( VolumetricScattering::SanitiseResolutionScale( 2u ) == 2u );
        STATIC_CHECK( VolumetricScattering::SanitiseResolutionScale( 9u ) == 4u );
    }

    TEST_CASE( "Volumetric scattering targets round up and never collapse", "[renderer][volumetric]" )
    {
        CHECK( VolumetricScattering::ScatterResolution( { 1920u, 1080u }, 2u ) == vec2<U16>( 960u, 540u ) );
        CHECK( VolumetricScattering::ScatterResolution( { 1921u, 1081u }, 2u ) == vec2<U16>( 961u, 541u ) );
        CHECK( VolumetricScattering::ScatterResolution( { 1921u, 1081u }, 4u ) == vec2<U16>( 481u, 271u ) );
        CHECK( VolumetricScattering::ScatterResolution( { 1u, 1u }, 4u ) == vec2<U16>( 1u, 1u ) );
        CHECK( VolumetricScattering::ScatterResolution( { 640u, 480u }, 1u ) == vec2<U16>( 640u, 480u ) );
    }

    TEST_CASE( "Volumetric scattering keeps the history of every view", "[renderer][volumetric]" )
    {
        std::array<VolumetricScattering::ViewHistory, 2> views{};

        U64 frame = 10u;
        for ( VolumetricScattering::ViewHistory& view : views )
        {
            CHECK_FALSE( view.begin( frame ) );
            view.markResolved();
        }

        for ( ++frame; frame < 13u; ++frame )
        {
            for ( VolumetricScattering::ViewHistory& view : views )
            {
                CHECK( view.begin( frame ) );
                view.markResolved();
            }
        }

        SECTION( "A camera cut resets only its own view" )
        {
            views[1].reset();
            CHECK( views[0].begin( frame ) );
            CHECK_FALSE( views[1].begin( frame ) );
            views[1].markResolved();
            CHECK( views[1].begin( frame + 1u ) );
        }

        SECTION( "A missed frame resets only its own view" )
        {
            CHECK( views[0].begin( frame ) );
            CHECK( views[0].begin( frame + 1u ) );
            CHECK_FALSE( views[1].begin( frame + 1u ) );
        }

        SECTION( "A march that resolved nothing leaves no history" )
        {
            views[1].reset();
            CHECK_FALSE( views[1].begin( frame ) );
            CHECK_FALSE( views[1].begin( frame + 1u ) );
        }
    }

    TEST_CASE( "Drawn LoD level follows the levels a mesh has", "[renderer][lod]" )
    {
        using LoDOffsets = std::array<std::pair<size_t, size_t>, RenderingComponent::MAX_LOD_LEVEL>;

        const LoDOffsets fourLevels{ { { 0u, 300u }, { 300u, 150u }, { 450u, 60u }, { 510u, 30u } } };
        CHECK( RenderingComponent::DrawnLoDLevel( fourLevels, 0u ) == 0u );
        CHECK( RenderingComponent::DrawnLoDLevel( fourLevels, 2u ) == 2u );
        CHECK( RenderingComponent::DrawnLoDLevel( fourLevels, 3u ) == 3u );
        CHECK( RenderingComponent::DrawnLoDLevel( fourLevels, RenderingComponent::MAX_LOD_LEVEL ) == 3u );

        // Object3D repeats a mesh's last partition for the levels it does not have.
        const LoDOffsets twoLevels{ { { 0u, 300u }, { 300u, 150u }, { 300u, 150u }, { 300u, 150u } } };
        CHECK( RenderingComponent::DrawnLoDLevel( twoLevels, 1u ) == 1u );
        CHECK( RenderingComponent::DrawnLoDLevel( twoLevels, 3u ) == 1u );

        // Without LoD partitions every level draws the node's own command.
        CHECK( RenderingComponent::DrawnLoDLevel( LoDOffsets{}, 2u ) == 0u );
        CHECK( RenderingComponent::DrawnLoDLevel( {}, 2u ) == 0u );
    }

    TEST_CASE( "Planar targets keep the render aspect ratio with the configured short side", "[renderer][reflection]" )
    {
        CHECK( GFXDevice::PlanarTargetResolution( vec2<U16>( 1920u, 1080u ), 1024u ) == vec2<U16>( 1820u, 1024u ) );
        CHECK( GFXDevice::PlanarTargetResolution( vec2<U16>( 1080u, 1920u ), 1024u ) == vec2<U16>( 1024u, 1820u ) );
        // Never sharper than the screen they are sampled from
        CHECK( GFXDevice::PlanarTargetResolution( vec2<U16>( 1280u, 720u ), 1024u ) == vec2<U16>( 1280u, 720u ) );
        // A minimised window still gets a valid target
        CHECK( GFXDevice::PlanarTargetResolution( vec2<U16>( 0u, 0u ), 1024u ) == vec2<U16>( 1u, 1u ) );
    }

    TEST_CASE( "Planar reflectors mirror the scene about their local +Y face", "[renderer][reflection]" )
    {
        // A 4 x 0.5 x 4 slab whose top face is the mirror
        const BoundingBox slab{ float3( -2.f, -0.25f, -2.f ), float3( 2.f, 0.25f, 2.f ) };

        SECTION( "An upright slab mirrors about its top face" )
        {
            const Plane<F32> plane = PlanarReflector::FacePlane( float3( 3.f, 1.f, -4.f ), quatf{}, float3( 1.f ), slab );
            CHECK( plane._normal.y == Catch::Approx( 1.f ) );
            CHECK( plane.signedDistanceToPoint( float3( 0.f, 1.25f, 0.f ) ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
            CHECK( plane.signedDistanceToPoint( float3( 7.f, 3.25f, 9.f ) ) == Catch::Approx( 2.f ) );
            CHECK( plane.signedDistanceToPoint( float3( 3.f, 1.f, -4.f ) ) < 0.f );
        }
        SECTION( "Scale moves the face along the mirror normal" )
        {
            const Plane<F32> plane = PlanarReflector::FacePlane( float3( 0.f ), quatf{}, float3( 5.f, 4.f, 5.f ), slab );
            CHECK( plane.signedDistanceToPoint( float3( 0.f, 1.f, 0.f ) ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        }
        SECTION( "A slab stood up facing +Z mirrors about its front face" )
        {
            const quatf standUp( WORLD_X_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 90.f } ) );
            const Plane<F32> plane = PlanarReflector::FacePlane( float3( 0.f, 2.f, -6.f ), standUp, float3( 1.f ), slab );
            CHECK( plane._normal.z == Catch::Approx( 1.f ) );
            CHECK( plane._normal.y == Catch::Approx( 0.f ).margin( 1e-5f ) );
            CHECK( plane.signedDistanceToPoint( float3( 1.f, 3.f, -5.75f ) ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
            CHECK( plane.signedDistanceToPoint( float3( 0.f, 2.f, 0.f ) ) > 0.f );
        }
        SECTION( "The face corners are the top corners of the bounds, on the face plane" )
        {
            const quatf standUp( WORLD_X_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 90.f } ) );
            const float3 position( 0.f, 2.f, -6.f );
            const float3 scale( 2.f, 1.f, 1.f );
            const Plane<F32> plane = PlanarReflector::FacePlane( position, standUp, scale, slab );
            const std::array<float3, 4> corners = PlanarReflector::FaceCorners( position, standUp, scale, slab );
            for ( const float3& corner : corners )
            {
                CAPTURE( corner.x, corner.y, corner.z );
                CHECK( plane.signedDistanceToPoint( corner ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
                CHECK( std::abs( corner.x ) == Catch::Approx( 4.f ) );
                CHECK( std::abs( corner.y - 2.f ) == Catch::Approx( 2.f ) );
            }
        }
    }

    TEST_CASE( "Planar reflectors render only the screen rectangle their face covers", "[renderer][reflection]" )
    {
        // An orthographic view of x in [-8, 8] and y in [-4, 4] onto a 200 x 100 target: 12.5 texels per unit
        Camera camera{ "planar-screen-rect-test", Camera::Mode::STATIC };
        camera.lookAt( float3( 0.f, 0.f, 10.f ), float3( 0.f ), WORLD_Y_AXIS );
        camera.setProjection( float4( -8.f, 8.f, -4.f, 4.f ), float2( 0.1f, 100.f ) );
        camera.updateLookAt();
        const mat4<F32> orthoViewProjection = Camera::FullViewProjection( camera.snapshot() );
        const vec2<U16> targetSize( 200u, 100u );
        const auto quad = []( const F32 x0, const F32 x1, const F32 y0, const F32 y1, const F32 z0, const F32 z1 )
        {
            return std::array<float3, 4>{ float3( x0, y0, z0 ), float3( x1, y0, z0 ), float3( x1, y1, z1 ), float3( x0, y1, z1 ) };
        };

        SECTION( "A face in view covers its texels plus the margin" )
        {
            CHECK( PlanarReflector::ScreenRect( quad( -4.f, 4.f, 0.f, 2.f, 0.f, 0.f ), orthoViewProjection, targetSize, vec2<I32>( 0, 0 ) ) == Rect<I32>( 50, 50, 100, 25 ) );
            CHECK( PlanarReflector::ScreenRect( quad( -4.f, 4.f, 0.f, 2.f, 0.f, 0.f ), orthoViewProjection, targetSize, vec2<I32>( 3, 2 ) ) == Rect<I32>( 47, 48, 106, 29 ) );
            // Partial texels round outwards
            CHECK( PlanarReflector::ScreenRect( quad( -3.96f, 3.96f, 0.04f, 1.96f, 0.f, 0.f ), orthoViewProjection, targetSize, vec2<I32>( 0, 0 ) ) == Rect<I32>( 50, 50, 100, 25 ) );
        }
        SECTION( "The rectangle stays inside the target" )
        {
            CHECK( PlanarReflector::ScreenRect( quad( 4.f, 12.f, -2.f, 2.f, 0.f, 0.f ), orthoViewProjection, targetSize, vec2<I32>( 3, 3 ) ) == Rect<I32>( 147, 22, 53, 56 ) );
            CHECK( PlanarReflector::ScreenRect( quad( -12.f, 12.f, -6.f, 6.f, 0.f, 0.f ), orthoViewProjection, targetSize, vec2<I32>( 8, 8 ) ) == Rect<I32>( 0, 0, 200, 100 ) );
        }
        SECTION( "A face off screen covers nothing" )
        {
            const Rect<I32> offScreen = PlanarReflector::ScreenRect( quad( 10.f, 12.f, -2.f, 2.f, 0.f, 0.f ), orthoViewProjection, targetSize, vec2<I32>( 3, 3 ) );
            CHECK( offScreen.z == 0 );
            CHECK( offScreen.w == 0 );
        }

        // A perspective view from the origin down -Z
        camera.lookAt( float3( 0.f ), float3( 0.f, 0.f, -1.f ), WORLD_Y_AXIS );
        camera.setProjection( 2.f, 60.f, float2( 0.1f, 100.f ) );
        camera.updateLookAt();
        const mat4<F32> viewProjection = Camera::FullViewProjection( camera.snapshot() );

        SECTION( "Only the part of a face in front of the eye counts" )
        {
            const Rect<I32> behind = PlanarReflector::ScreenRect( quad( -1.f, 1.f, -1.f, -1.f, 2.f, 5.f ), viewProjection, targetSize, vec2<I32>( 0, 0 ) );
            CHECK( behind.z == 0 );
            CHECK( behind.w == 0 );

            // A floor running from behind the eye to in front of it reaches down to the bottom edge and across the screen, but stays
            // below the horizon
            const Rect<I32> floor = PlanarReflector::ScreenRect( quad( -1.f, 1.f, -1.f, -1.f, 5.f, -5.f ), viewProjection, targetSize, vec2<I32>( 0, 0 ) );
            CHECK( floor == Rect<I32>( 0, 0, 200, floor.w ) );
            CHECK( floor.w > 0 );
            CHECK( floor.w < 50 );
        }
        SECTION( "A face thousands of units across that crosses the eye plane still reaches the screen edge" )
        {
            // WarScene's water, 4608 units across, seen from just above its surface: it fills the screen below the horizon
            camera.lookAt( float3( 0.f, 0.25f, 0.f ), float3( 0.f, 0.25f, -1.f ), WORLD_Y_AXIS );
            camera.updateLookAt();
            const Rect<I32> water = PlanarReflector::ScreenRect( quad( -2304.f, 2304.f, 0.f, 0.f, 2304.f, -2304.f ),
                                                                 Camera::FullViewProjection( camera.snapshot() ),
                                                                 targetSize,
                                                                 vec2<I32>( 0, 0 ) );
            CHECK( water == Rect<I32>( 0, 0, 200, 50 ) );
        }
        SECTION( "Points on the mirror plane keep their screen position in the reflected view" )
        {
            camera.lookAt( float3( 2.f, 3.f, 8.f ), float3( 0.f ), WORLD_Y_AXIS );
            camera.updateLookAt();
            Camera reflected{ "planar-screen-rect-reflected", Camera::Mode::STATIC };
            reflected.fromCamera( camera );
            reflected.setReflection( Plane<F32>( WORLD_Y_AXIS, 0.f ) );
            reflected.updateLookAt();

            const float4 point( 1.5f, 0.f, -2.f, 1.f );
            const float4 viewClip = Camera::FullViewProjection( camera.snapshot() ) * point;
            const float4 reflectedClip = Camera::FullViewProjection( reflected.snapshot() ) * point;
            CHECK( reflectedClip.x / reflectedClip.w == Catch::Approx( viewClip.x / viewClip.w ).margin( 1e-4f ) );
            CHECK( reflectedClip.y / reflectedClip.w == Catch::Approx( viewClip.y / viewClip.w ).margin( 1e-4f ) );
        }
    }

    TEST_CASE( "Submesh siblings post-render their mesh once every frame", "[renderer][scene_graph]" )
    {
        struct Node
        {
            Node* _parent = nullptr;
            U64 _frame = U64_MAX;
            bool _renders = false;
        };

        // Two submeshes under separate transform-only nodes that share a transform-only parent
        Node mesh{ ._renders = true };
        Node armature{ ._parent = &mesh };
        Node leftBone{ ._parent = &armature };
        Node rightBone{ ._parent = &armature };

        const auto claim = []( Node& firstAncestor, const U64 frame )
        {
            return ClaimPostRenderAncestor( &firstAncestor,
                                            frame,
                                            []( const Node& node ) { return node._parent; },
                                            []( Node& node ) -> U64& { return node._frame; },
                                            []( const Node& node ) { return node._renders; } );
        };

        // Nothing but the frame number changes between frames: no simulation tick is needed to rearm the walk
        for ( const U64 frame : { 0u, 1u, 2u } )
        {
            CAPTURE( frame );
            CHECK( claim( leftBone, frame ) == &mesh );
            CHECK( claim( leftBone, frame ) == nullptr );
            CHECK( claim( rightBone, frame ) == nullptr );
        }

        // A hierarchy with no rendering ancestor has nothing to post-render
        mesh._renders = false;
        CHECK( claim( rightBone, 3u ) == nullptr );
    }

    TEST_CASE( "LoD counter groups are found by name and capped", "[renderer][lod]" )
    {
        const U8 group = RenderingComponent::RegisterLoDCounterGroup( "unit-test-lod-group" );
        REQUIRE( group < RenderingComponent::MAX_LOD_COUNTER_GROUPS );
        CHECK( RenderingComponent::RegisterLoDCounterGroup( "unit-test-lod-group" ) == group );
        CHECK( RenderingComponent::LoDCounterGroupName( group ) == "unit-test-lod-group" );
        CHECK( RenderingComponent::LoDCounterGroupName( RenderingComponent::NO_LOD_COUNTER_GROUP ).empty() );

        for ( U8 i = 0u; i < RenderingComponent::MAX_LOD_COUNTER_GROUPS; ++i )
        {
            const U8 filler = RenderingComponent::RegisterLoDCounterGroup( Util::StringFormat( "unit-test-lod-fill-{}", i ) );
            DIVIDE_UNUSED( filler );
        }
        CHECK( RenderingComponent::LoDCounterGroupCount() == RenderingComponent::MAX_LOD_COUNTER_GROUPS );
        CHECK( RenderingComponent::RegisterLoDCounterGroup( "unit-test-lod-overflow" ) == RenderingComponent::NO_LOD_COUNTER_GROUP );
    }

    TEST_CASE( "Draw command record sizes match their expected layout", "[renderer][gpu_data]" )
    {
        STATIC_CHECK( sizeof(IndirectIndexedDrawCommand) == 20u );
        STATIC_CHECK( sizeof(IndirectNonIndexedDrawCommand) == 16u );
        STATIC_CHECK( sizeof(GenericDrawCommand) == 40u );
    }

    TEST_CASE( "Hi-Z dispatch covers indirect commands within device limits", "[renderer][occlusion][render_smoke]" )
    {
        struct TestCase
        {
            U32 _count;
            U32 _maxX;
            U32 _maxY;
            bool _valid;
            U32 _x;
            U32 _y;
        };
        constexpr std::array cases{
            TestCase{ 0u, 0u, 0u, true, 0u, 0u },
            TestCase{ 1u, 0u, 1u, false, 0u, 0u },
            TestCase{ 1u, 1u, 0u, false, 0u, 0u },
            TestCase{ 1u, 1u, 1u, true, 1u, 1u },
            TestCase{ 64u, 1u, 1u, true, 1u, 1u },
            TestCase{ 65u, 1u, 1u, false, 0u, 0u },
            TestCase{ 65u, 1u, 2u, true, 1u, 2u },
            TestCase{ 269u, 3u, 2u, true, 3u, 2u },
            TestCase{ 4194240u, 65535u, 1u, true, 65535u, 1u },
            TestCase{ 4194241u, 65535u, 1u, false, 0u, 0u },
            TestCase{ 4194241u, 65535u, 2u, true, 65535u, 2u },
            TestCase{ U32_MAX, 65535u, 1024u, false, 0u, 0u },
            TestCase{ U32_MAX, 65535u, 1025u, true, 65535u, 1025u },
            TestCase{ U32_MAX, 1u, 67108864u, true, 1u, 67108864u }
        };

        for ( const TestCase& test : cases )
        {
            CAPTURE( test._count, test._maxX, test._maxY );
            OcclusionCullDispatch dispatch{ 99u, 99u };
            REQUIRE( TryPlanOcclusionCullDispatch( test._count, test._maxX, test._maxY, dispatch ) == test._valid );
            CHECK( dispatch._groupsX == test._x );
            CHECK( dispatch._groupsY == test._y );
            if ( !test._valid || test._count == 0u )
            {
                continue;
            }

            const U64 required = (to_U64( test._count ) + OCCLUSION_CULL_GROUP_SIZE - 1u) / OCCLUSION_CULL_GROUP_SIZE;
            CHECK( HIZ_CULL_GROUP_COUNT( test._count, OCCLUSION_CULL_GROUP_SIZE ) == required );
            const U64 dispatched = to_U64( dispatch._groupsX ) * dispatch._groupsY;
            CHECK( dispatched >= required );
            CHECK( dispatched - required < dispatch._groupsX );
            CHECK( dispatched <= U32_MAX );

            const std::array<U64, 3u> entities{
                0u, std::min( to_U64( dispatch._groupsX ) * OCCLUSION_CULL_GROUP_SIZE, to_U64( test._count ) - 1u ),
                to_U64( test._count ) - 1u
            };
            for ( const U64 entity : entities )
            {
                const U32 group = to_U32( entity / OCCLUSION_CULL_GROUP_SIZE );
                const U32 lane = to_U32( entity % OCCLUSION_CULL_GROUP_SIZE );
                const U32 x = group % dispatch._groupsX;
                const U32 y = group / dispatch._groupsX;
                REQUIRE( y < dispatch._groupsY );
                const U32 shaderGroup = HIZ_CULL_GROUP_INDEX( x, y, dispatch._groupsX );
                CHECK( shaderGroup == group );
                CHECK( HIZ_CULL_ENTITY_INDEX( shaderGroup, lane, OCCLUSION_CULL_GROUP_SIZE ) == entity );
            }
            const U32 lastGroup = HIZ_CULL_GROUP_INDEX( dispatch._groupsX - 1u, dispatch._groupsY - 1u, dispatch._groupsX );
            CHECK( lastGroup == dispatched - 1u );
        }

        constexpr U32 count = 269u;
        OcclusionCullDispatch dispatch{};
        REQUIRE( TryPlanOcclusionCullDispatch( count, 3u, 2u, dispatch ) );
        std::array<U8, count> visits{};
        U32 padding = 0u;
        for ( U32 y = 0u; y < dispatch._groupsY; ++y )
        {
            for ( U32 x = 0u; x < dispatch._groupsX; ++x )
            {
                const U32 group = HIZ_CULL_GROUP_INDEX( x, y, dispatch._groupsX );
                if ( group >= HIZ_CULL_GROUP_COUNT( count, OCCLUSION_CULL_GROUP_SIZE ) )
                {
                    padding += OCCLUSION_CULL_GROUP_SIZE;
                    continue;
                }
                for ( U32 lane = 0u; lane < OCCLUSION_CULL_GROUP_SIZE; ++lane )
                {
                    const U32 entity = HIZ_CULL_ENTITY_INDEX( group, lane, OCCLUSION_CULL_GROUP_SIZE );
                    if ( entity >= count )
                    {
                        ++padding;
                    }
                    else
                    {
                        ++visits[entity];
                    }
                }
            }
        }
        CHECK( padding == dispatch._groupsX * dispatch._groupsY * OCCLUSION_CULL_GROUP_SIZE - count );
        CHECK( std::ranges::all_of( visits, []( const U8 visitCount ) { return visitCount == 1u; } ) );
    }

    TEST_CASE("Sampled image fallback resolution copies only when needed", "[renderer][descriptors][sampled-images]")
    {
        DescriptorSet source{};
        DescriptorSetBinding& buffer = AddBinding( source, PerDrawSlot::TEX_1, ShaderStageVisibility::VERTEX);
        buffer._data._type = DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC;
        buffer._data._buffer._range = { 3u, 5u };
        DescriptorSetBinding& missing = AddBinding( source, PerDrawSlot::TEX_3, ShaderStageVisibility::FRAGMENT);
        Set(missing._data, ImageView{}, SamplerDescriptor{});

        DescriptorSet scratch{};
        Set(AddBinding( scratch, PerDrawSlot::UBO_1, ShaderStageVisibility::FRAGMENT)._data, ImageView{}, ImageUsage::SHADER_READ);
        const DescriptorSet originalScratch = scratch;
        const DescriptorSetEntry entry{ &source, DescriptorSetUsage::PER_DRAW, false };
        vector<Reflection::ImageEntry> images{};
        Reflection::ImageEntry otherSet{};
        otherSet._bindingSet = to_base(DescriptorSetUsage::PER_FRAME);
        otherSet._bindingSlot = to_base( PerFrameSlot::WORLD_AO );
        images.push_back(otherSet);
        CHECK_FALSE(ResolveSampledImages(entry, images, scratch, SetTestSampledImageFallback));
        CHECK_FALSE(scratch != originalScratch);
        CHECK(source._bindingCount == 2u);

        Reflection::ImageEntry existing{};
        existing._bindingSet = to_base(DescriptorSetUsage::PER_DRAW);
        existing._bindingSlot = to_base( PerDrawSlot::TEX_3 );
        existing._stageVisibility = to_U16(ShaderStageVisibility::FRAGMENT);
        existing._textureType = TextureType::TEXTURE_2D;
        images.push_back(existing);
        Reflection::ImageEntry omitted = existing;
        omitted._bindingSlot = to_base( PerDrawSlot::TEX_7 );
        omitted._textureType = TextureType::TEXTURE_2D_ARRAY;
        omitted._isDepth = true;
        images.push_back(omitted);

        REQUIRE(ResolveSampledImages(entry, images, scratch, SetTestSampledImageFallback));
        CHECK(source._bindingCount == 2u);
        CHECK(source._bindings[1]._data._sampledImage._image._targetType == TextureType::COUNT);
        REQUIRE(scratch._bindingCount == 3u);
        CHECK(scratch._bindings[0]._data._buffer._range == BufferRange<>{3u, 5u});
        CHECK(scratch._bindings[1]._slot == to_base( PerDrawSlot::TEX_3 ));
        CHECK(scratch._bindings[1]._data._sampledImage._image._targetType == TextureType::TEXTURE_2D);
        CHECK(scratch._bindings[2]._slot == to_base( PerDrawSlot::TEX_7 ));
        CHECK(scratch._bindings[2]._shaderStageVisibility == to_U16(ShaderStageVisibility::FRAGMENT));
        CHECK(scratch._bindings[2]._data._sampledImage._image._targetType == TextureType::TEXTURE_2D_ARRAY);
        CHECK(scratch._bindings[2]._data._sampledImage._sampler._depthCompareFunc == ComparisonFunction::LEQUAL);

        DescriptorSet nextSource{};
        const DescriptorSetEntry nextEntry{ &nextSource, DescriptorSetUsage::PER_DRAW, false };
        REQUIRE(ResolveSampledImages(nextEntry, images, scratch, SetTestSampledImageFallback));
        CHECK(nextSource._bindingCount == 0u);
        REQUIRE(scratch._bindingCount == 2u);
        CHECK(scratch._bindings[0]._slot == to_base( PerDrawSlot::TEX_3 ));
        CHECK(scratch._bindings[1]._slot == to_base( PerDrawSlot::TEX_7 ));
        CHECK(scratch._bindings[2]._data._type == DescriptorSetBindingType::COUNT);
    }

    TEST_CASE("Sampled image fallback cache tracks transitions and dirty snapshots", "[renderer][descriptors][sampled-images]")
    {
        SampledImageResolutionCache cache{};
        AddBinding( cache._resolvedSet, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT)._data._type =
            DescriptorSetBindingType::UNIFORM_BUFFER_STATIC;

        CHECK_FALSE(cache.update(false, false));
        CHECK(cache.update(true, false));
        CHECK_FALSE(cache.update(true, false));
        cache._resolvedSet._bindings[0]._slot = to_base( PerDrawSlot::TEX_3 );
        CHECK(cache.update(true, false));
        CHECK_FALSE(cache.update(true, false));

        // Only active bindings are bound, so stale storage past _bindingCount must not invalidate the snapshot.
        cache._resolvedSet._bindings[15]._slot = to_base( PerDrawSlot::TEX_9 );
        CHECK_FALSE(cache.update(true, false));
        AddBinding( cache._resolvedSet, PerDrawSlot::TEX_9, ShaderStageVisibility::FRAGMENT)._data._type =
            DescriptorSetBindingType::UNIFORM_BUFFER_STATIC;
        CHECK(cache.update(true, false));
        cache._resolvedSet._bindings[0]._slot = to_base( PerDrawSlot::TEX_4 );
        CHECK_FALSE(cache.update(true, true));
        CHECK_FALSE(cache.update(true, false));

        CHECK_FALSE(cache.update(false, false));
        CHECK(cache.update(true, false));
        CHECK_FALSE(cache.update(true, false));
        CHECK_FALSE(cache.update(false, true));
        CHECK(cache.update(true, true));
        CHECK_FALSE(cache.update(true, false));
    }

    TEST_CASE("Render bin geometry keys order both buffer handles", "[renderer][render-bin]")
    {
        const RenderBinGeometrySortKey first{
            PoolHandle{1u, 1u, 0u},
            PoolHandle{3u, 2u, 0u}
        };
        const RenderBinGeometrySortKey same{
            PoolHandle{1u, 1u, 0u},
            PoolHandle{3u, 2u, 0u}
        };
        const RenderBinGeometrySortKey laterVertex{
            PoolHandle{2u, 1u, 0u},
            PoolHandle{1u, 1u, 0u}
        };
        const RenderBinGeometrySortKey laterIndex{
            PoolHandle{1u, 1u, 0u},
            PoolHandle{4u, 2u, 0u}
        };
        const RenderBinGeometrySortKey laterGeneration{
            PoolHandle{1u, 2u, 0u},
            PoolHandle{1u, 1u, 0u}
        };

        CHECK_FALSE(RenderBinGeometrySortKeyLess(first, same));
        CHECK_FALSE(RenderBinGeometrySortKeyLess(same, first));
        CHECK(RenderBinGeometrySortKeyLess(first, laterVertex));
        CHECK(RenderBinGeometrySortKeyLess(first, laterIndex));
        CHECK(RenderBinGeometrySortKeyLess(first, laterGeneration));
        CHECK_FALSE(RenderBinGeometrySortKeyLess(laterVertex, first));
    }

    TEST_CASE( "Render bin state order groups shaders and keeps transparency last on request", "[renderer][render-bin]" )
    {
        const auto makeItem = []( const I64 shaderKey, const F32 distanceSq, const bool hasTransparency )
        {
            RenderBinItem item{};
            item._shaderKey          = shaderKey;
            item._distanceToCameraSq = distanceSq;
            item._hasTransparency    = hasTransparency;
            return item;
        };

        // Two shaders alternate by distance. The lower shader key also has a transparent item.
        const std::array<RenderBinItem, 5u> items
        {
            makeItem( 2, 1.f, false ),
            makeItem( 1, 2.f, false ),
            makeItem( 1, 0.f, true ),
            makeItem( 2, 3.f, false ),
            makeItem( 1, 4.f, false )
        };

        const auto distancesInOrder = [&items]( const auto& isLess )
        {
            std::array<RenderBinItem, 5u> sorted = items;
            std::stable_sort( sorted.begin(), sorted.end(), isLess );

            std::array<F32, 5u> distances{};
            std::ranges::transform( sorted, distances.begin(), &RenderBinItem::_distanceToCameraSq );
            return distances;
        };

        CHECK( distancesInOrder( RenderBinItemStateLess )          == std::array<F32, 5u>{ 0.f, 2.f, 4.f, 1.f, 3.f } );
        CHECK( distancesInOrder( RenderBinItemStateAlphaLastLess ) == std::array<F32, 5u>{ 2.f, 4.f, 1.f, 3.f, 0.f } );
    }

    TEST_CASE( "Depth passes group draws by state except for the alpha-tested depth pass", "[renderer][render-bin]" )
    {
        constexpr RenderStagePass displayPrePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS };
        constexpr RenderStagePass displayColourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        constexpr RenderStagePass shadowPass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS };

        CHECK( RenderQueue::GetSortOrder( displayPrePass, RenderBinType::OPAQUE )          == RenderingOrder::BY_STATE_ALPHA_LAST );
        CHECK( RenderQueue::GetSortOrder( shadowPass, RenderBinType::OPAQUE )              == RenderingOrder::BY_STATE_ALPHA_LAST );
        CHECK( RenderQueue::GetSortOrder( shadowPass, RenderBinType::ALPHA_TESTED )        == RenderingOrder::BY_STATE );
        CHECK( RenderQueue::GetSortOrder( displayColourPass, RenderBinType::ALPHA_TESTED ) == RenderingOrder::BY_STATE );
        CHECK( RenderQueue::GetSortOrder( displayPrePass, RenderBinType::ALPHA_TESTED )    == RenderingOrder::FRONT_TO_BACK );
    }

    TEST_CASE("Shadow invalidation selects layers without hiding full cache changes", "[renderer][shadow]")
    {
        CHECK(ShadowLayerUpdateMask(4u, 1u, true, false) == 1u);
        CHECK(ShadowLayerUpdateMask(4u, 0b1010u, true, false) == 0b1010u);
        CHECK(ShadowLayerUpdateMask(4u, 1u | 4u, true, false) == 5u);
        CHECK(ShadowLayerUpdateMask(4u, 0u, true, false) == 0u);
        CHECK(ShadowLayerUpdateMask(4u, 1u, false, false) == 15u);
        CHECK(ShadowLayerUpdateMask(4u, 1u, true, true) == 15u);
        CHECK(ShadowLayerUpdateMask(4u, 0u, false, false) == 15u);
        CHECK(ShadowLayerUpdateMask(4u, 0b10000u, true, false) == 0u);
        CHECK(ShadowLayerUpdateMask(1u, 1u, true, false) == 1u);
        CHECK(ShadowLayerUpdateMask(0u, U32_MAX, false, true) == 0u);
        CHECK(ShadowLayerMask(32u) == U32_MAX);
        CHECK(ShadowLayerSelected(U32_MAX, 31u));
        CHECK_FALSE(ShadowLayerSelected(U32_MAX, 32u));
    }

    TEST_CASE( "Pending casters only retry affected cascades and preserve other invalidations", "[renderer][shadow]" )
    {
        ShadowRefreshFeedback feedback{};
        feedback._pendingCascades[1] = true;
        feedback._pendingCascades[3] = true;
        const U32 retries = feedback.pendingCascadeMask();
        const auto retry = BuildShadowRefreshPlan( 4u,        //layerCount
                                                   0u,        //dirtyLayers
                                                   true,      //cacheValid
                                                   false,     //staticDirty
                                                   false,     //dynamicDirty
                                                   retries ); //pendingCascades
        CHECK( retry._staticMask == 0u );
        CHECK( retry._dynamicMask == 10u );
        const auto resized = BuildShadowRefreshPlan( 3u,        //layerCount
                                                     1u,        //dirtyLayers
                                                     true,      //cacheValid
                                                     false,     //staticDirty
                                                     false,     //dynamicDirty
                                                     retries ); //pendingCascades
        CHECK( resized._staticMask == 1u );
        CHECK( resized._dynamicMask == 3u );
        CHECK( BuildShadowRefreshPlan( 4u,                              //layerCount
                                       0u,                              //dirtyLayers
                                       false,                           //cacheValid
                                       false,                           //staticDirty
                                       false,                           //dynamicDirty
                                       retries ).updateMask() == 15u ); //pendingCascades
        CHECK( BuildShadowRefreshPlan( 4u,                              //layerCount
                                       0u,                              //dirtyLayers
                                       true,                            //cacheValid
                                       false,                           //staticDirty
                                       true,                            //dynamicDirty
                                       retries ).updateMask() == 15u ); //pendingCascades
    }

    TEST_CASE("Shadow refresh plans separate static rebuilds from dynamic recomposition", "[renderer][shadow][render_smoke]")
    {
        const auto check = [](const U8 layers, const U32 dirtyLayers, const bool cacheValid,
                              const bool staticDirty, const bool dynamicDirty,
                              const U32 expectedStatic, const U32 expectedDynamic)
        {
            const ShadowRefreshPlan plan = BuildShadowRefreshPlan(layers, dirtyLayers, cacheValid, staticDirty, dynamicDirty);
            CHECK(plan._staticMask == expectedStatic);
            CHECK(plan._dynamicMask == expectedDynamic);
        };
        check(3u, 0u, true, false, false, 0u, 0u);
        check(3u, 0u, true, false, true, 0u, 7u);
        check(3u, 0u, true, true, false, 7u, 7u);
        check(3u, 0u, true, true, true, 7u, 7u);
        check(3u, 0u, false, false, false, 7u, 7u);
        check(3u, 1u, true, false, false, 1u, 1u);
        check(3u, 1u, true, false, true, 1u, 7u);
        check(3u, 8u, true, false, false, 0u, 0u);
        check(1u, 0u, true, false, true, 0u, 1u);
        check(1u, 0u, false, false, false, 1u, 1u);
        check(0u, U32_MAX, false, true, true, 0u, 0u);
        check(32u, 1u << 31u, true, false, false, 1u << 31u, 1u << 31u);
        check(32u, 0u, false, false, false, U32_MAX, U32_MAX);
    }

    TEST_CASE("Shadow static caches require matching ownership projection and coverage", "[renderer][shadow][render_smoke]")
    {
        const ShadowStaticCacheKey key
        {
            ._owner = 42,
            ._coverageRevision = 3u,
            ._renderMask = 7u,
            ._resolution = {2048u, 2048u},
            ._visibilityDistances = {1000.f, 500.f},
            ._samples = 2u,
            ._splitCount = 3u
        };
        auto projectionKey = key;
        projectionKey._viewProjection[0] = 1.f;
        ShadowStaticCacheState projectionCache{};
        projectionCache.complete(projectionKey, false);
        projectionKey._viewProjection[0] = 1.f + SHADOW_MATRIX_TOLERANCE * 0.5f;
        CHECK(projectionCache.needsRefresh(projectionKey, false));
        projectionKey._viewProjection[0] = 1.f + SHADOW_MATRIX_TOLERANCE * 2.f;
        CHECK(projectionCache.needsRefresh(projectionKey, false));

        ShadowStaticCacheState cache{};
        CHECK(cache.needsRefresh(key, false));
        cache.complete(key, false);
        CHECK_FALSE(cache.needsRefresh(key, false));
        CHECK(cache.needsRefresh(key, true));

        for (size_t field = 0u; field < 10u; ++field)
        {
            ShadowStaticCacheKey changed = key;
            switch (field)
            {
                case 0u: ++changed._owner; break;
                case 1u: changed._viewProjection[12] = 1.f; break;
                case 2u: ++changed._coverageRevision; break;
                case 3u: changed._renderMask ^= 1u; break;
                case 4u: ++changed._resolution[0]; break;
                case 5u: ++changed._resolution[1]; break;
                case 6u: changed._samples = 0u; break;
                case 7u: ++changed._splitCount; break;
                case 8u: changed._visibilityDistances[1] += 1.f; break;
                case 9u: changed._rangeCameraEye[0] += 1.f; break;
                default: break;
            }
            CAPTURE(field);
            CHECK(cache.needsRefresh(changed, false));
        }
        cache.complete(key, true);
        CHECK(cache.needsRefresh(key, false));
        cache.complete(key, false);
        CHECK_FALSE(cache.needsRefresh(key, false));
        cache._valid = false;
        CHECK(cache.needsRefresh(key, false));
    }

    TEST_CASE( "Shadow static caches are written only once a base proves stable", "[renderer][shadow][render_smoke]" )
    {
        ShadowStaticCacheKey key
        {
            ._owner = 42,
            ._resolution = { 2048u, 2048u },
            ._samples = 2u,
            ._splitCount = 4u
        };
        const auto refresh = []( ShadowStaticCacheState& cache, const ShadowStaticCacheKey& requested, const bool staticDirty, const bool allowBuild )
        {
            const ShadowStaticCacheAction action = cache.plan( requested, staticDirty, allowBuild );
            if ( action == ShadowStaticCacheAction::BUILD )
            {
                cache.complete( requested, false );
            }
            return action;
        };

        ShadowStaticCacheState cache{};
        // A base seen for the first time is drawn without the cache.
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BYPASS );
        CHECK_FALSE( cache._valid );
        // The same base again earns its cache, and is reused from then on.
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BUILD );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::REUSE );
        CHECK( refresh( cache, key, false, false ) == ShadowStaticCacheAction::REUSE );

        // A static caster that changes on every refresh never writes the cache and never reuses a stale one.
        for ( U32 step = 0u; step < 4u; ++step )
        {
            CAPTURE( step );
            CHECK( refresh( cache, key, true, true ) == ShadowStaticCacheAction::BYPASS );
            CHECK_FALSE( cache._valid );
        }
        // Once it settles, the next refresh rebuilds the base.
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BUILD );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::REUSE );

        // A view that changes on every refresh never writes the cache either. The base it leaves behind is untouched,
        // so coming straight back to that view reuses it.
        const ShadowStaticCacheKey cachedKey = key;
        for ( U32 step = 1u; step <= 4u; ++step )
        {
            key._viewProjection[12] = to_F32( step );
            CAPTURE( step );
            CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BYPASS );
        }
        CHECK( refresh( cache, cachedKey, false, true ) == ShadowStaticCacheAction::REUSE );
        // Views that take turns never ask for the same base twice in a row, even if one of them is cached.
        for ( U32 step = 0u; step < 2u; ++step )
        {
            CAPTURE( step );
            CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BYPASS );
            CHECK( refresh( cache, cachedKey, false, true ) == ShadowStaticCacheAction::REUSE );
        }
        // Once one of them stays, its base replaces the cached one.
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BYPASS );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BUILD );
        CHECK( refresh( cache, cachedKey, false, true ) == ShadowStaticCacheAction::BYPASS );
        CHECK( refresh( cache, cachedKey, false, true ) == ShadowStaticCacheAction::BUILD );
        // A static caster that changes while a view is away spoils that view's base.
        CHECK( refresh( cache, key, true, true ) == ShadowStaticCacheAction::BYPASS );
        CHECK( refresh( cache, cachedKey, false, true ) == ShadowStaticCacheAction::BYPASS );
        CHECK( refresh( cache, cachedKey, false, true ) == ShadowStaticCacheAction::BUILD );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BYPASS );

        // Without the caller's permission a stable base keeps bypassing, then builds once permitted.
        CHECK( refresh( cache, key, false, false ) == ShadowStaticCacheAction::BYPASS );
        CHECK( refresh( cache, key, false, false ) == ShadowStaticCacheAction::BYPASS );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BUILD );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::REUSE );

        // Casters still loading leave the base incomplete, so the next refresh builds it again.
        CHECK( cache.plan( key, true, true ) == ShadowStaticCacheAction::BYPASS );
        CHECK( cache.plan( key, false, true ) == ShadowStaticCacheAction::BUILD );
        cache.complete( key, true );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::BUILD );
        CHECK( refresh( cache, key, false, true ) == ShadowStaticCacheAction::REUSE );
    }

    TEST_CASE( "Shadow refresh plans separate forced layers from view-dependent ones", "[renderer][shadow][render_smoke]" )
    {
        // A moved player view asks about every layer but forces none.
        const ShadowRefreshPlan view = BuildShadowRefreshPlan( 4u,     //layerCount
                                                               0u,     //dirtyLayers
                                                               true,   //cacheValid
                                                               false,  //staticDirty
                                                               false,  //dynamicDirty
                                                               0u,     //pendingCascades
                                                               0u,     //dynamicLayers
                                                               true ); //viewDirty
        CHECK( view.updateMask() == 0u );
        CHECK( view._viewMask == 0b1111u );
        CHECK( view.candidateMask() == 0b1111u );

        // Moved dynamic casters redraw their layers over the cached static base.
        const ShadowRefreshPlan casters = BuildShadowRefreshPlan( 4u,      //layerCount
                                                                  0u,      //dirtyLayers
                                                                  true,    //cacheValid
                                                                  false,   //staticDirty
                                                                  false,   //dynamicDirty
                                                                  0b0100u, //pendingCascades
                                                                  0b0001u, //dynamicLayers
                                                                  false ); //viewDirty
        CHECK( casters._staticMask == 0u );
        CHECK( casters._dynamicMask == 0b0101u );
        CHECK( casters._viewMask == 0u );

        // Layers outside the light are never selected.
        const ShadowRefreshPlan clipped = BuildShadowRefreshPlan( 2u,      //layerCount
                                                                  0u,      //dirtyLayers
                                                                  true,    //cacheValid
                                                                  false,   //staticDirty
                                                                  false,   //dynamicDirty
                                                                  0u,      //pendingCascades
                                                                  0b1100u, //dynamicLayers
                                                                  true );  //viewDirty
        CHECK( clipped.candidateMask() == 0b0011u );
    }

    TEST_CASE( "A dynamic caster that changes cascade has the one it left redrawn once", "[renderer][shadow][render_smoke]" )
    {
        U32 holding = 0u;
        const auto move = [&holding]( const U32 reached, const U32 drewDynamic )
        {
            const U32 redrawn = ShadowLayersForMovedCasters( reached, holding );
            holding = ShadowDynamicLayersAfterRefresh( holding, redrawn, drewDynamic );
            return redrawn;
        };

        // The caster moves inside cascade 1.
        CHECK( move( 0b0010u, 0b0010u ) == 0b0010u );
        // It crosses into cascade 2. Cascade 1 is redrawn to drop its old shadow.
        CHECK( move( 0b0100u, 0b0100u ) == 0b0110u );
        // From then on only cascade 2 follows it.
        CHECK( move( 0b0100u, 0b0100u ) == 0b0100u );
        // A cascade redrawn for another reason without drawing it changes nothing for the caster.
        holding = ShadowDynamicLayersAfterRefresh( holding, 0b1000u, 0u );
        CHECK( holding == 0b0100u );
        // A cascade it reaches without being drawn into is redrawn for that move and not remembered.
        CHECK( move( 0b0101u, 0b0100u ) == 0b0101u );
        CHECK( move( 0b0100u, 0b0100u ) == 0b0100u );

        std::array<bool, 4> flags{};
        flags[0] = true;
        flags[3] = true;
        CHECK( ShadowLayerFlagMask( flags ) == 0b1001u );
    }

    TEST_CASE( "Moved casters reach only the cascades they overlap across the light", "[renderer][shadow][render_smoke]" )
    {
        // A light pointing straight down whose map covers x and z in [-10, 10] around the origin.
        const mat4<F32> view         = Camera::LookAt( float3{ 0.f, 50.f, 0.f }, float3{ 0.f, 0.f, 0.f }, float3{ 0.f, 0.f, -1.f } );
        const mat4<F32> projection   = Camera::Ortho( -10.f,   //left
                                                      10.f,    //right
                                                      -10.f,   //bottom
                                                      10.f,    //top
                                                      0.1f,    //zNear
                                                      100.f ); //zFar
        const mat4<F32> shadowMatrix = ShadowMap::BiasedViewProjection( mat4<F32>::Multiply( projection, view ) );

        CHECK( CSMCasterReachesCascade( shadowMatrix, float3{ 0.f, 0.f, 0.f }, 1.f, 0.f ) );
        // Where the caster sits along the light does not matter.
        CHECK( CSMCasterReachesCascade( shadowMatrix, float3{ 9.f, 500.f, -9.f }, 1.f, 0.f ) );
        CHECK( CSMCasterReachesCascade( shadowMatrix, float3{ 9.f, -500.f, -9.f }, 1.f, 0.f ) );
        // A sphere that crosses the edge reaches the map. One fully outside does not.
        CHECK( CSMCasterReachesCascade( shadowMatrix, float3{ 10.9f, 0.f, 0.f }, 1.f, 0.f ) );
        CHECK_FALSE( CSMCasterReachesCascade( shadowMatrix, float3{ 11.1f, 0.f, 0.f }, 1.f, 0.f ) );
        CHECK( CSMCasterReachesCascade( shadowMatrix, float3{ 0.f, 0.f, -10.9f }, 1.f, 0.f ) );
        CHECK_FALSE( CSMCasterReachesCascade( shadowMatrix, float3{ 0.f, 0.f, 11.1f }, 1.f, 0.f ) );
        // A caster too small for the cascade's size cull never draws into it.
        CHECK_FALSE( CSMCasterReachesCascade( shadowMatrix, float3{ 0.f, 0.f, 0.f }, 1.f, 2.5f ) );
        CHECK( CSMCasterReachesCascade( shadowMatrix, float3{ 0.f, 0.f, 0.f }, 1.f, 2.f ) );

        // One cascade per size band, all with the same footprint, so only the caster's size decides.
        const auto& bands = Config::Lighting::CSM_CASTER_SIZE_BANDS;
        std::array<mat4<F32>, std::size( bands )> shadowMatrices{};
        std::array<F32, std::size( bands )>       splitEnds{};
        U32 drawsMarked = 0u;
        for ( size_t i = 0u; i < std::size( bands ); ++i )
        {
            shadowMatrices[i] = shadowMatrix;
            splitEnds[i]      = i + 1u < std::size( bands ) ? bands[i + 1u]._fromDistance : F32_MAX;
            drawsMarked      |= bands[i]._drawsMarkedCasters ? 1u << i : 0u;
        }
        const BoundingSphere tiny{ float3{ 0.f, 0.f, 0.f }, bands[0]._minExtent * 0.25f };
        CHECK( ShadowMap::CascadesReachedBy( shadowMatrices, splitEnds, tiny, CasterSizeCull::ALL_BANDS ) == 0u );
        // Cascades that draw marked casters at any size have to follow one that moves.
        CHECK( ShadowMap::CascadesReachedBy( shadowMatrices, splitEnds, tiny, CasterSizeCull::UNMARKED_BANDS ) == drawsMarked );
        // A caster locked visible is drawn into every cascade, also where marked casters no longer are.
        CHECK( ShadowMap::CascadesReachedBy( shadowMatrices, splitEnds, tiny, CasterSizeCull::NONE ) == (1u << std::size( bands )) - 1u );
        const BoundingSphere outside{ float3{ 20.f, 0.f, 0.f }, 1.f };
        CHECK( ShadowMap::CascadesReachedBy( shadowMatrices, splitEnds, outside, CasterSizeCull::NONE ) == 0u );
    }

    TEST_CASE("CSM cached bounds preserve static and dynamic scene-fit coverage", "[renderer][shadow][render_smoke]")
    {
        ShadowCasterBounds staticBounds{};
        staticBounds.add(BoundingBox{float3{-10.f, -5.f, -7.f}, float3{1.f, 2.f, 3.f}});
        ShadowCasterBounds feedback{};
        feedback.add(ShadowCasterBounds{});
        CHECK_FALSE(feedback._valid);
        feedback.add(staticBounds);
        CHECK(feedback._valid);
        CHECK(feedback._bounds._min == staticBounds._bounds._min);
        feedback.reset();
        feedback.add(BoundingBox{float3{-2.f}, float3{20.f, 30.f, 40.f}});
        feedback.add(staticBounds);
        CHECK(feedback._bounds._min == float3{-10.f, -5.f, -7.f});
        CHECK(feedback._bounds._max == float3{20.f, 30.f, 40.f});
    }

    TEST_CASE("Shadow cache restore commands retain separate colour and depth layers", "[renderer][shadow][render_smoke]")
    {
        const auto floatMoments = GLUtil::InternalFormatAndDataType(
            GFXImageFormat::RG, GFXDataFormat::FLOAT_32, GFXImagePacking::UNNORMALIZED);
        const auto defaultPacking = GLUtil::InternalFormatAndDataType(
            GFXImageFormat::RG, GFXDataFormat::FLOAT_32, TextureDescriptor{}._packing);
        CHECK(floatMoments._format == defaultPacking._format);
        CHECK(floatMoments._dataType == gl46core::GL_FLOAT);
        CHECK(defaultPacking._dataType == gl46core::GL_FLOAT);
        CHECK_FALSE(RTBlitEntry{}._copySamples);
        GFX::CommandBuffer source;
        ShadowMap::restoreStaticBase(INVALID_RENDER_TARGET_ID, INVALID_RENDER_TARGET_ID, 3u, source);
        GFX::CommandBuffer commands;
        commands.add(source, 0u, 1u);
        source.clear();
        REQUIRE(commands.commands().size() == 1u);
        const auto& recorded = *commands.commands().front()->As<GFX::BlitRenderTargetCommand>();
        REQUIRE(recorded._params.size() == 2u);
        CHECK(IsValid(recorded._params));
        for (const auto& entry : recorded._params)
        {
            CHECK(entry._copySamples);
            CHECK(entry._input._layerOffset == 3u);
            CHECK(entry._output._layerOffset == 0u);
            CHECK(entry._input._index == entry._output._index);
            CHECK(entry._layerCount == 1u);
        }
        CHECK(recorded._params[1]._input._index == RT_DEPTH_ATTACHMENT_IDX);
    }

    TEST_CASE("Spotlight static bases survive dynamic refresh and retry pending shaders", "[renderer][shadow][spot-cache][render_smoke]")
    {
        std::array<ShadowStaticCacheState, 2> layers{};
        const ShadowStaticCacheKey key{._owner = 42, ._samples = 0u, ._splitCount = 0u};
        const auto initial = BuildShadowRefreshPlan(1u, 0u, false, false, false);
        CHECK(layers[0].needsRefresh(key, ShadowLayerSelected(initial._staticMask, 0u)));
        layers[0].complete(key, false);
        const auto animated = BuildShadowRefreshPlan(1u, 0u, true, false, true);
        CHECK(animated._dynamicMask == 1u);
        CHECK_FALSE(layers[0].needsRefresh(key, ShadowLayerSelected(animated._staticMask, 0u)));
        CHECK(layers[1].needsRefresh(key, false));

        const auto wind = BuildShadowRefreshPlan(1u, 1u, true, false, true);
        CHECK(layers[0].needsRefresh(key, ShadowLayerSelected(wind._staticMask, 0u)));
        layers[0].complete(key, true);
        CHECK(layers[0].needsRefresh(key, false));
        layers[0].complete(key, false);
        CHECK_FALSE(layers[0].needsRefresh(key, false));

        auto reassigned = key;
        ++reassigned._owner;
        CHECK(layers[0].needsRefresh(reassigned, false));
        auto movedLight = key;
        movedLight._viewProjection[12] = SHADOW_MATRIX_TOLERANCE * 0.5f;
        CHECK_FALSE(layers[0].needsRefresh(movedLight, false));
        movedLight._viewProjection[12] = 2.f;
        CHECK(layers[0].needsRefresh(movedLight, false));
        auto movedCamera = key;
        movedCamera._rangeCameraEye[2] = 50.f;
        CHECK(layers[0].needsRefresh(movedCamera, false));
        auto multisampled = key;
        multisampled._samples = 2u;
        CHECK(layers[0].needsRefresh(multisampled, false));
    }

    TEST_CASE("Shadow refresh fallback preserves full-render layer selection", "[renderer][shadow][render_smoke]")
    {
        for (const U8 layers : {U8{0u}, U8{1u}, U8{3u}, U8{4u}, U8{32u}})
        {
            for (const U32 dirtyLayers : {0u, 1u, 5u, 8u, U32_MAX})
            {
                for (const bool cacheValid : {false, true})
                {
                    for (const bool staticDirty : {false, true})
                    {
                        for (const bool dynamicDirty : {false, true})
                        {
                            CAPTURE(layers, dirtyLayers, cacheValid, staticDirty, dynamicDirty);
                            const ShadowRefreshPlan plan = BuildShadowRefreshPlan(
                                layers, dirtyLayers, cacheValid, staticDirty, dynamicDirty);
                            CHECK(plan.updateMask() == ShadowLayerUpdateMask(
                                layers, dirtyLayers, cacheValid, staticDirty || dynamicDirty));
                            CHECK((plan._staticMask & ~plan._dynamicMask) == 0u);
                        }
                    }
                }
            }
        }
    }

    TEST_CASE("Shadow blur and mip ranges cover only selected layers", "[renderer][shadow]")
    {
        for (U32 mask = 0u; mask < 16u; ++mask)
        {
            CAPTURE(mask);
            U32 visited = 0u;
            U8 previousEnd = 0u;
            bool firstRange = true;
            ForEachShadowLayerRange(mask, 4u, [&](const U8 first, const U8 count)
            {
                CHECK(count > 0u);
                CHECK(first + count <= 4u);
                CHECK((firstRange || first > previousEnd));
                firstRange = false;
                previousEnd = first + count;
                for (U8 layer = first; layer < first + count; ++layer)
                {
                    CHECK(ShadowLayerSelected(mask, layer));
                    CHECK_FALSE(ShadowLayerSelected(visited, layer));
                    visited |= U32{1u} << layer;
                }
            });
            CHECK(visited == mask);
        }
        for (U8 first = 0u; first < 4u; ++first)
        {
            for (U8 relative = 0u; relative < 4u - first; ++relative)
            {
                CHECK(ShadowBlurTexelScale(first) * ShadowBlurTexelScale(relative) ==
                      ShadowBlurTexelScale(to_U8(first + relative)));
            }
        }
        CHECK(ShadowBlurTexelScale(0u) == 1.f);
        CHECK(ShadowBlurTexelScale(3u) == 0.125f);
        U32 calls = 0u;
        ForEachShadowLayerRange(U32_MAX, 32u, [&](const U8 first, const U8 count)
        {
            CHECK(first == 0u);
            CHECK(count == 32u);
            ++calls;
        });
        CHECK(calls == 1u);
        ForEachShadowLayerRange(U32_MAX, 0u, [&](U8, U8) { FAIL("Empty layer sets must not schedule work"); });
    }

    TEST_CASE("Shadow invalidation filters light type and caller supplied bounds", "[renderer][shadow]")
    {
        const BoundingSphere source{float3{0.f}, 500.f};
        const BoundingSphere influence{float3{0.f}, 100.f};
        LightPool::MovingVolume request{ ._volume = source, ._layerMask = 1u, ._lightType = LightType::POINT, ._influenceBounds = influence };
        CHECK(request.affectsLight(LightType::POINT, BoundingSphere{float3{109.f, 0.f, 0.f}, 10.f}));
        CHECK_FALSE(request.affectsLight(LightType::POINT, BoundingSphere{float3{111.f, 0.f, 0.f}, 10.f}));
        CHECK_FALSE(request.affectsLight(LightType::SPOT, BoundingSphere{float3{0.f}, 10.f}));
        CHECK_FALSE(request.affectsLight(LightType::DIRECTIONAL, BoundingSphere{float3{0.f}, 10.f}));
        request._volume = BoundingSphere{float3{1000.f}, 10.f};
        CHECK_FALSE(request.affectsLight(LightType::POINT, BoundingSphere{float3{0.f}, 10.f}));
        request._lightType = LightType::DIRECTIONAL;
        request._influenceBounds.reset();
        CHECK(request.affectsLight(LightType::DIRECTIONAL, BoundingSphere{float3{0.f}, 10.f}));
        const LightPool::MovingVolume geometryChange{source, true};
        CHECK(geometryChange._layerMask == 0u);
        CHECK(geometryChange.affectsLight(LightType::POINT, BoundingSphere{float3{0.f}, 10.f}));
        CHECK(geometryChange.affectsLight(LightType::SPOT, BoundingSphere{float3{0.f}, 10.f}));
    }

    namespace Attorney
    {
        class ParticleEmitterTestAccess
        {
        public:
            static void SetSimulationData( ParticleEmitter& emitter, const std::shared_ptr<ParticleData>& data )
            {
                emitter._particles = data;
            }

            static auto& Upload(ParticleEmitter& emitter, const U64 frame, const float3* forwardAxis = nullptr)
            {
                return emitter.getUpload(frame, forwardAxis);
            }

            static auto Pack(ParticleEmitter& emitter, const ParticleData& data, const float3* axis, const U32 count)
            {
                emitter._sortKeys.resize(data.totalCount());
                emitter._packedInstances.resize(data.totalCount());
                emitter.packInstances(data, axis, count);
                return emitter._packedInstances.data();
            }

            static void SetStreaks(ParticleEmitter& emitter, const F32 shutter, const F32 velocityRange)
            {
                emitter._appliedSettings._velocityShutter = shutter;
                emitter._velocityRange = velocityRange;
            }
        };
    }

    TEST_CASE( "Only ready emitters accept bursts and disabling cancels pending requests", "[particles]" )
    {
        platformInitRunListener::PlatformInit();
        using Access = Attorney::ParticleEmitterTestAccess;
        ParticleEmitter emitter{ ResourceDescriptor<ParticleEmitter>{ "particle_burst" } };
        emitter.enableEmitter( true );
        CHECK_FALSE( emitter.queueBurst( 1u ) );
        const auto data = std::make_shared<ParticleData>( 4u, to_U32( ParticleDataProperties::PROPERTIES_POS ) );
        Access::SetSimulationData( emitter, data );
        SCOPE_EXIT
        {
            Access::SetSimulationData( emitter, nullptr );
        };
        CHECK_FALSE( emitter.queueBurst( 1u ) );
        const auto source = std::make_shared<ParticleSource>();
        emitter.addSource( source );
        CHECK_FALSE( emitter.queueBurst( 0u ) );
        REQUIRE( emitter.queueBurst( 2u ) );
        CHECK( emitter.getAliveParticleCount() == 0u );
        source->emit( 1u, data );
        CHECK( emitter.getAliveParticleCount() == 2u );

        REQUIRE( emitter.queueBurst( 1u ) );
        emitter.enableEmitter( false );
        CHECK_FALSE( emitter.queueBurst( 1u ) );
        emitter.enableEmitter( true );
        source->emit( 1u, data );
        CHECK( emitter.getAliveParticleCount() == 2u );
    }

    TEST_CASE("Particle uploads share OIT views and retain forward order through frame retirement", "[renderer][particles]")
    {
        platformInitRunListener::PlatformInit();
        ParticleEmitter emitter{ ResourceDescriptor<ParticleEmitter>{ "particle_upload_lifetime" } };
        using Access = Attorney::ParticleEmitterTestAccess;
        auto& shared = Access::Upload(emitter, 0u);
        shared._uploaded = true;
        shared._handles[1] = { 7u, 1u };
        GenericDrawCommand& command = shared._commands.emplace_back();
        command._sourceBuffers = shared._handles.data();
        command._sourceBuffersCount = to_U16(shared._handles.size());
        command._cmd.instanceCount = 17u;
        const GenericDrawCommand queued = command;

        const float3 north{0.f, 0.f, -1.f}, east{1.f, 0.f, 0.f};
        auto& forward = Access::Upload(emitter, 0u, &north);
        REQUIRE(&forward != &shared);
        forward._uploaded = true;
        forward._handles[1] = { 8u, 1u };
        for (U32 view = 0u; view < 32u; ++view)
        {
            CHECK(&Access::Upload(emitter, 0u) == &shared);
        }
        CHECK(&Access::Upload(emitter, 0u, &north) == &forward);
        CHECK(emitter.uploadOverflowCount() == 0u);
        CHECK(&Access::Upload(emitter, 0u, &east) == &shared);
        CHECK(emitter.uploadOverflowCount() == 1u);
        CHECK(queued._sourceBuffers[1] == GPUBuffer::Handle{7u, 1u});
        CHECK(queued._cmd.instanceCount == 17u);

        for (U64 frame = 1u; frame < Config::MAX_FRAMES_IN_FLIGHT; ++frame)
        {
            CHECK(&Access::Upload(emitter, frame) != &shared);
            CHECK(&Access::Upload(emitter, frame, &east) != &forward);
            CHECK(shared._uploaded);
            CHECK(forward._uploaded);
        }
        CHECK(&Access::Upload(emitter, Config::MAX_FRAMES_IN_FLIGHT, &east) == &forward);
        CHECK_FALSE(forward._uploaded);
        CHECK_FALSE(shared._uploaded);
        CHECK(emitter.uploadOverflowCount() == 1u);
    }

    TEST_CASE("Particle streaks pack velocity over its live range and age into the colour bytes", "[renderer][particles]")
    {
        platformInitRunListener::PlatformInit();
        ParticleEmitter emitter{ ResourceDescriptor<ParticleEmitter>{ "particle_streak_packing" } };
        ParticleData particles(2u, to_U32(ParticleDataProperties::PROPERTIES_POS) | to_U32(ParticleDataProperties::PROPERTIES_VEL) |
                                   to_U32(ParticleDataProperties::PROPERTIES_COLOR));
        particles._colour[0] = particles._colour[1] = FColour4{0.2f, 0.4f, 0.6f, 0.8f};
        particles._velocity[0].set(20.f, -10.f, 0.f, 0.f);
        particles._velocity[1].set(-20.f, 0.f, 5.f, 0.f);
        particles._misc[0].y = 0.f;
        particles._misc[1].y = 1.f;
        using Access = Attorney::ParticleEmitterTestAccess;

        Access::SetStreaks(emitter, 0.02f, 20.f);
        const auto* streaks = Access::Pack(emitter, particles, nullptr, 2u);
        CHECK(streaks[0]._colour == UColour4{255u, 64u, 128u, 0u});
        CHECK(streaks[1]._colour == UColour4{1u, 128u, 160u, 255u});

        // Particles at rest must stay at rest instead of dividing by zero
        particles._velocity[0].set(0.f, 0.f, 0.f, 0.f);
        Access::SetStreaks(emitter, 0.02f, 0.f);
        CHECK(Access::Pack(emitter, particles, nullptr, 1u)[0]._colour == UColour4{128u, 128u, 128u, 0u});

        Access::SetStreaks(emitter, 0.f, 20.f);
        CHECK(Access::Pack(emitter, particles, nullptr, 1u)[0]._colour == Util::ToByteColour(particles._colour[0]));
    }

    TEST_CASE("Forward particles sort the live prefix by view depth and preserve colour and size", "[renderer][particles]")
    {
        platformInitRunListener::PlatformInit();
        ParticleEmitter emitter{ ResourceDescriptor<ParticleEmitter>{ "particle_upload_order" } };
        ParticleData particles(4u, to_U32(ParticleDataProperties::PROPERTIES_POS) | to_U32(ParticleDataProperties::PROPERTIES_COLOR));
        particles._position[0].set(100.f, 0.f, -1.f, 0.5f);
        particles._position[1].set(0.f, 0.f, -3.f, 2.f);
        particles._position[2].set(1.f, 0.f, -3.f, 1.f);
        particles._position[3].set(0.f, 0.f, -100.f, 7.f);
        particles._colour[0] = FColour4{1.f, 0.f, 0.f, 1.f};
        particles._colour[1] = FColour4{0.f, 1.f, 0.f, 0.5f};
        particles._colour[2] = FColour4{0.f, 0.f, 1.f, 0.f};
        using Access = Attorney::ParticleEmitterTestAccess;
        const float3 north{0.f, 0.f, -1.f};
        const auto checkParticle = [&particles](const auto& instance, const U32 index)
        {
            const float4& position = particles._position[index];
            CHECK(instance._positionSize == std::array{position.x, position.y, position.z, position.w});
            CHECK(instance._colour == Util::ToByteColour(particles._colour[index]));
        };
        const auto* northInstances = Access::Pack(emitter, particles, &north, 3u);
        const std::array<U32, 3> expected{1u, 2u, 0u};
        for (U32 i = 0u; i < expected.size(); ++i)
        {
            checkParticle(northInstances[i], expected[i]);
        }
        const float3 east{1.f, 0.f, 0.f};
        const auto* eastInstances = Access::Pack(emitter, particles, &east, 3u);
        checkParticle(eastInstances[0], 0u);
        const auto* shared = Access::Pack(emitter, particles, nullptr, 2u);
        checkParticle(shared[0], 0u);
        checkParticle(shared[1], 1u);
    }

    TEST_CASE("Render packages retain immutable per-view particle commands", "[renderer][particles]")
    {
        GenericDrawCommandContainer first;
        first.emplace_back()._cmd.instanceCount = 2u;
        GenericDrawCommandContainer second;
        second.emplace_back()._cmd.instanceCount = 9u;
        RenderPackage firstPackage;
        RenderPackage secondPackage;
        firstPackage.drawCommandsOverride(&first);
        secondPackage.drawCommandsOverride(&second);
        GFX::DrawCommand queued;
        queued._drawCommands = *firstPackage.drawCommandsOverride();
        firstPackage.drawCommandsOverride(&second);
        CHECK(queued._drawCommands.front()._cmd.instanceCount == 2u);
        CHECK(secondPackage.drawCommandsOverride()->front()._cmd.instanceCount == 9u);
        Clear(firstPackage);
        CHECK(firstPackage.drawCommandsOverride() == nullptr);
    }

    template<typename T>
    concept UniformScalarCanBeSet = requires( UniformData& uniforms, const T& value )
    {
        uniforms.set( 1u, PushConstantType::VEC4, value );
    };

    static_assert( UniformScalarCanBeSet<float4> );
    static_assert( UniformScalarCanBeSet<std::array<float4, 2>> );
    static_assert( !UniformScalarCanBeSet<vector<float4>> );
    static_assert( !UniformScalarCanBeSet<std::vector<float4>> );
    static_assert( sizeof(float4) == 4u * sizeof(F32) );

    TEST_CASE( "SSAO keeps the blur kernel size of each resolution", "[renderer][ssao]" )
    {
        Configuration::SSAOSettings fullRes;
        Configuration::SSAOSettings halfRes;
        fullRes.BlurKernelSize = 0;
        halfRes.BlurKernelSize = 4;

        CHECK( SSAO::ConfiguredBlurKernelSizes( fullRes, halfRes ) == std::array<I32, 2>{ 0, 4 } );
    }

    TEST_CASE( "SSAO resizes all full- and half-resolution targets together", "[renderer][ssao]" )
    {
        struct TestTarget
        {
            vec2<U16> _resolution{};
            U32 _resizeCount = 0u;

            void resize( const U16 width, const U16 height )
            {
                _resolution.set( width, height );
                ++_resizeCount;
            }
        };

        TestTarget output;
        TestTarget blur;
        TestTarget halfOutput;
        TestTarget halfDepthAndNormals;

        const auto checkTargets = [&]( const vec2<U16> resolution, const vec2<U16> halfResolution, const U32 count )
        {
            CHECK( output._resolution.width == resolution.width );
            CHECK( output._resolution.height == resolution.height );
            CHECK( blur._resolution.width == resolution.width );
            CHECK( blur._resolution.height == resolution.height );
            CHECK( halfOutput._resolution.width == halfResolution.width );
            CHECK( halfOutput._resolution.height == halfResolution.height );
            CHECK( halfDepthAndNormals._resolution.width == halfResolution.width );
            CHECK( halfDepthAndNormals._resolution.height == halfResolution.height );
            CHECK( output._resizeCount == count );
            CHECK( blur._resizeCount == count );
            CHECK( halfOutput._resizeCount == count );
            CHECK( halfDepthAndNormals._resizeCount == count );
        };

        SSAO::ResizeTargets( { 1920u, 1080u }, output, blur, halfOutput, halfDepthAndNormals );
        checkTargets( { 1920u, 1080u }, { 960u, 540u }, 1u );

        SSAO::ResizeTargets( { 1279u, 719u }, output, blur, halfOutput, halfDepthAndNormals );
        checkTargets( { 1279u, 719u }, { 640u, 360u }, 2u );

        SSAO::ResizeTargets( { 1u, 1u }, output, blur, halfOutput, halfDepthAndNormals );
        checkTargets( { 1u, 1u }, { 1u, 1u }, 3u );
    }

    TEST_CASE( "Half-resolution SSAO downsampling covers each source texel", "[renderer][shader][ssao]" )
    {
        using std::min;

        for ( const U16 size : std::array<U16, 6>{ { 1u, 2u, 3u, 5u, 1279u, 65535u } } )
        {
            CAPTURE( size );
            const I32 sourceSize = size;
            const I32 targetSize = SSAO::HalfResolution( { size, size } ).width;
            std::vector<bool> covered( size, false );
            for ( I32 pixel = 0; pixel < targetSize; ++pixel )
            {
                for ( const I32 offset : { 0, 1 } )
                {
                    const I32 source = SSAO_DOWNSAMPLE_SOURCE_PIXEL( pixel, offset, sourceSize - 1 );
                    REQUIRE( source >= 0 );
                    REQUIRE( source < sourceSize );
                    CHECK( source == min( pixel * 2 + offset, sourceSize - 1 ) );
                    covered[to_size( source )] = true;
                }
            }
            CHECK( std::ranges::all_of( covered, []( const bool value ) { return value; } ) );
        }
    }

    TEST_CASE( "Half-resolution SSAO upsampling follows the bilinear footprint", "[renderer][shader][ssao]" )
    {
        using std::clamp;
        using std::floor;
        using std::max;

        const auto sourcePixels = []( const I32 fullPixel, const I32 fullSize, const I32 halfSize )
        {
            const F32 uv = ( to_F32( fullPixel ) + 0.5f ) / to_F32( fullSize );
            const F32 halfPosition = SSAO_HALF_GRID_POSITION( uv * to_F32( fullSize ), to_F32( fullSize ), to_F32( fullSize & 1 ) );
            const I32 base = to_I32( floor( halfPosition ) );
            return std::array<I32, 2>{ {
                SSAO_CLAMP_SOURCE_PIXEL( base, 0, 0, halfSize - 1 ),
                SSAO_CLAMP_SOURCE_PIXEL( base, 1, 0, halfSize - 1 )
            } };
        };

        CHECK( ( sourcePixels( 0, 1, 1 ) == std::array<I32, 2>{ { 0, 0 } } ) );
        CHECK( ( sourcePixels( 0, 4, 2 ) == std::array<I32, 2>{ { 0, 0 } } ) );
        CHECK( ( sourcePixels( 1, 4, 2 ) == std::array<I32, 2>{ { 0, 1 } } ) );
        CHECK( ( sourcePixels( 2, 4, 2 ) == std::array<I32, 2>{ { 0, 1 } } ) );
        CHECK( ( sourcePixels( 3, 4, 2 ) == std::array<I32, 2>{ { 1, 1 } } ) );
        CHECK( ( sourcePixels( 0, 5, 3 ) == std::array<I32, 2>{ { 0, 0 } } ) );
        CHECK( ( sourcePixels( 1, 5, 3 ) == std::array<I32, 2>{ { 0, 1 } } ) );
        CHECK( ( sourcePixels( 2, 5, 3 ) == std::array<I32, 2>{ { 0, 1 } } ) );
        CHECK( ( sourcePixels( 3, 5, 3 ) == std::array<I32, 2>{ { 1, 2 } } ) );
        CHECK( ( sourcePixels( 4, 5, 3 ) == std::array<I32, 2>{ { 2, 2 } } ) );
    }

    TEST_CASE( "Half-resolution SSAO reconstructs the selected source pixel without stretching odd edges", "[renderer][shader][ssao]" )
    {
        using std::floor;
        using std::max;
        using std::min;

        for ( const I32 fullSize : { 1, 2, 3, 4, 5, 719, 1279, 1920, 65535 } )
        {
            CAPTURE( fullSize );
            const I32 halfSize = (fullSize + 1) / 2;
            for ( I32 halfPixel = 0; halfPixel < halfSize; ++halfPixel )
            {
                const F32 blockCenter = min( to_F32( halfPixel * 2 + 1 ), to_F32( fullSize ) - 0.5f );
                const F32 halfPosition = SSAO_HALF_GRID_POSITION( blockCenter, to_F32( fullSize ), to_F32( fullSize & 1 ) );
                REQUIRE( halfPosition == Catch::Approx( to_F32( halfPixel ) ).margin( 0.00001f ) );

                for ( const I32 offset : { 0, 1 } )
                {
                    const I32 sourcePixel = SSAO_DOWNSAMPLE_SOURCE_PIXEL( halfPixel, offset, fullSize - 1 );
                    const F32 uv = SSAO_SOURCE_UV( to_F32( sourcePixel ), to_F32( fullSize ) );
                    const F32 reconstructedPixel = uv * to_F32( fullSize ) - 0.5f;
                    REQUIRE( reconstructedPixel == Catch::Approx( to_F32( sourcePixel ) ).margin( 0.004f ) );
                    REQUIRE( to_I32( SSAO_HALF_SAMPLE_POSITION( uv, to_F32( fullSize ) ) ) == halfPixel );
                }
            }
        }
    }

    TEST_CASE( "SSAO uploads kernel elements independently for both quality modes", "[renderer][ssao]" )
    {
        std::array<UniformData, 2> modes;
        vector<float4> fullKernel( 32u );
        vector<float4> halfKernel( 24u );
        for ( size_t i = 0u; i < fullKernel.size(); ++i )
        {
            fullKernel[i].set( to_F32(i), -to_F32(i), to_F32(i) * 0.1f, 1.f );
        }
        for ( size_t i = 0u; i < halfKernel.size(); ++i )
        {
            halfKernel[i].set( -to_F32(i), to_F32(i), to_F32(i) * 0.2f, 0.f );
        }

        const auto checkKernel = []( const UniformData& uniforms, const vector<float4>& expected )
        {
            REQUIRE( uniforms.entries().size() == 1u );
            const UniformData::Entry& entry = uniforms.entries().front();
            REQUIRE( entry._bindingHash == _ID( "sampleKernel" ) );
            REQUIRE( entry._type == PushConstantType::VEC4 );
            REQUIRE( entry._range._length == expected.size() * 4u * sizeof(F32) );
            CHECK( std::memcmp( uniforms.data( entry._range._startOffset ), expected.data(), entry._range._length ) == 0 );
        };

        SSAO::UploadSampleKernel( modes[1], halfKernel );
        SSAO::UploadSampleKernel( modes[0], fullKernel );
        checkKernel( modes[1], halfKernel );
        checkKernel( modes[0], fullKernel );

        halfKernel[0].set( 0.5f, 0.25f, 0.125f, 0.f );
        SSAO::UploadSampleKernel( modes[1], halfKernel );
        SSAO::UploadSampleKernel( modes[0], fullKernel );
        checkKernel( modes[1], halfKernel );
        checkKernel( modes[0], fullKernel );
    }

    TEST_CASE( "OpenGL object labels respect the device length limit", "[renderer][opengl]" )
    {
        std::array<char, 500> storage;
        storage.fill( 'x' );
        const std::string_view label{ storage.data(), storage.size() };
        CHECK( GLUtil::ObjectLabelLength( label.substr( 0u, 12u ), 256u ) == 12u );
        CHECK( GLUtil::ObjectLabelLength( label.substr( 0u, 255u ), 256u ) == 255u );
        CHECK( GLUtil::ObjectLabelLength( label.substr( 0u, 256u ), 256u ) == 255u );
        CHECK( GLUtil::ObjectLabelLength( label, 256u ) == 255u );
        CHECK( GLUtil::ObjectLabelLength( label, 1u ) == 0u );
        CHECK( GLUtil::ObjectLabelLength( label, 0u ) == 0u );

        const std::string_view substring{ storage.data() + 1u, 3u };
        CHECK( GLUtil::ObjectLabelLength( substring, 256u ) == 3u );
        CHECK( GLUtil::ObjectLabelLength( substring, 3u ) == 2u );
    }

    TEST_CASE( "OpenGL texture unit ranges fit tracked and device limits", "[renderer][opengl]" )
    {
        constexpr U32 trackedUnits = GLStateTracker::MAX_BOUND_TEXTURE_UNITS;

        CHECK( GLStateTracker::IsTextureUnitRangeValid( 0u, trackedUnits, trackedUnits ) );
        CHECK( GLStateTracker::IsTextureUnitRangeValid( trackedUnits - 2u, 2u, 255u ) );
        CHECK( GLStateTracker::IsTextureUnitRangeValid( trackedUnits - 1u, 1u, trackedUnits ) );
        CHECK_FALSE( GLStateTracker::IsTextureUnitRangeValid( 0u, 0u, trackedUnits ) );
        CHECK_FALSE( GLStateTracker::IsTextureUnitRangeValid( trackedUnits - 1u, 2u, trackedUnits ) );
        // Device units beyond the tracked bind maps cannot be bound through the tracker
        CHECK_FALSE( GLStateTracker::IsTextureUnitRangeValid( trackedUnits, 1u, 255u ) );
        CHECK( GLStateTracker::IsTextureUnitRangeValid( 14u, 2u, 16u ) );
        CHECK_FALSE( GLStateTracker::IsTextureUnitRangeValid( 15u, 2u, 16u ) );
        CHECK_FALSE( GLStateTracker::IsTextureUnitRangeValid( 1u, U32_MAX, trackedUnits ) );
    }

    TEST_CASE( "OpenGL texture batches preserve holes and explicit unbinds", "[renderer][opengl][texture_bind_queue]" )
    {
        GLTextureBindQueue queue;
        REQUIRE( queue.queue( 5u, 50u, 500u ) );
        REQUIRE( queue.queue( 1u, 10u, 100u ) );
        REQUIRE( queue.queue( 4u, 40u, 400u ) );
        REQUIRE( queue.queue( 2u, 20u, 200u ) );
        bool unbind = false;
        SECTION( "An untouched slot keeps its current texture and sampler within one batch" )
        {
        }
        SECTION( "An explicit unbind contributes zero handles to the same batch" )
        {
            unbind = true;
            REQUIRE( queue.queue( 3u, 0u, 0u ) );
        }

        U32 reads = 0u, batches = 0u;
        queue.flush(
            [&]( const U8 slot, gl46core::GLuint& texture, gl46core::GLuint& sampler )
            {
                CHECK( slot == 3u );
                ++reads;
                texture = 30u;
                sampler = 300u;
            },
            [&]( const U8 first, const U32 count, const gl46core::GLuint* textures, const gl46core::GLuint* samplers )
            {
                ++batches;
                REQUIRE( first == 1u );
                REQUIRE( count == 5u );
                const std::array<gl46core::GLuint, 5> expectedTextures{ { 10u, 20u, unbind ? 0u : 30u, 40u, 50u } };
                const std::array<gl46core::GLuint, 5> expectedSamplers{ { 100u, 200u, unbind ? 0u : 300u, 400u, 500u } };
                for ( size_t i = 0u; i < count; ++i )
                {
                    CHECK( textures[i] == expectedTextures[i] );
                    CHECK( samplers[i] == expectedSamplers[i] );
                }
            } );
        CHECK( batches == 1u );
        CHECK( reads == (unbind ? 0u : 1u) );
    }

    TEST_CASE( "OpenGL texture queues coalesce updates across the full tracked range", "[renderer][opengl][texture_bind_queue]" )
    {
        GLTextureBindQueue queue;
        constexpr U8 last = GLStateTracker::MAX_BOUND_TEXTURE_UNITS - 1u;
        REQUIRE( queue.queue( 0u, 0u, 0u ) );
        REQUIRE( queue.queue( 0u, 10u, 100u ) );
        REQUIRE( queue.queue( last, 20u, 200u ) );
        REQUIRE( queue.queue( last, 0u, 0u ) );
        U32 reads = 0u, batches = 0u;
        const auto readBinding = [&]( const U8, gl46core::GLuint& texture, gl46core::GLuint& sampler )
        {
            ++reads;
            texture = 30u;
            sampler = 300u;
        };
        const auto bindRange = [&]( const U8 first, const U32 count, const gl46core::GLuint* textures, const gl46core::GLuint* samplers )
        {
            ++batches;
            REQUIRE( first == 0u );
            REQUIRE( count == GLStateTracker::MAX_BOUND_TEXTURE_UNITS );
            CHECK( textures[0] == 10u );
            CHECK( samplers[0] == 100u );
            CHECK( textures[last] == 0u );
            CHECK( samplers[last] == 0u );
            for ( size_t slot = 1u; slot < last; ++slot )
            {
                CHECK( textures[slot] == 30u );
                CHECK( samplers[slot] == 300u );
            }
        };
        queue.flush( readBinding, bindRange );
        CHECK( reads == GLStateTracker::MAX_BOUND_TEXTURE_UNITS - 2u );
        CHECK( batches == 1u );
        queue.flush( readBinding, bindRange );
        REQUIRE( queue.queue( 2u, 40u, 400u ) );
        queue.clear();
        queue.flush( readBinding, bindRange );
        CHECK( batches == 1u );
    }

    TEST_CASE( "OpenGL texture batches bind reset holes as zero names", "[renderer][opengl][texture_bind_queue]" )
    {
        GLTextureBindQueue queue;
        REQUIRE( queue.queue( 0u, 10u, 100u ) );
        REQUIRE( queue.queue( 2u, 20u, 200u ) );
        U32 batches = 0u;
        queue.flush(
            []( const U8, gl46core::GLuint& texture, gl46core::GLuint& sampler )
            {
                texture = GL_NULL_HANDLE;
                sampler = GL_NULL_HANDLE;
            },
            [&]( const U8 first, const U32 count, const gl46core::GLuint* textures, const gl46core::GLuint* samplers )
            {
                ++batches;
                CHECK( first == 0u );
                REQUIRE( count == 3u );
                CHECK( textures[1] == 0u );
                CHECK( samplers[1] == 0u );
            } );
        CHECK( batches == 1u );
    }

    TEST_CASE( "OpenGL texture queues submit a lone unbind without replaying previous requests", "[renderer][opengl][texture_bind_queue]" )
    {
        GLTextureBindQueue queue;
        REQUIRE( queue.queue( 0u, 10u, 100u ) );
        queue.clear();
        constexpr U8 last = GLStateTracker::MAX_BOUND_TEXTURE_UNITS - 1u;
        REQUIRE( queue.queue( last, 0u, 0u ) );
        U32 reads = 0u, batches = 0u;
        queue.flush(
            // Must stay returnable: a non-returning lambda (e.g. FAIL) makes MSVC flag flush()'s post-read code as unreachable (C4702).
            [&]( const U8, gl46core::GLuint&, gl46core::GLuint& )
            {
                ++reads;
            },
            [&]( const U8 first, const U32 count, const gl46core::GLuint* textures, const gl46core::GLuint* samplers )
            {
                ++batches;
                CHECK( first == last );
                REQUIRE( count == 1u );
                CHECK( textures[0] == 0u );
                CHECK( samplers[0] == 0u );
            } );
        CHECK( batches == 1u );
        CHECK( reads == 0u );
    }

    TEST_CASE( "OpenGL texture queues turn pending binds of deleted names into unbinds", "[renderer][opengl][texture_bind_queue]" )
    {
        GLTextureBindQueue queue;
        REQUIRE( queue.queue( 1u, 10u, 100u ) );
        REQUIRE( queue.queue( 3u, 30u, 300u ) );
        REQUIRE( queue.queue( 4u, 10u, 400u ) );
        queue.invalidate( 10u );
        U32 batches = 0u;
        queue.flush(
            []( const U8 slot, gl46core::GLuint& texture, gl46core::GLuint& sampler )
            {
                CHECK( slot == 2u );
                texture = 20u;
                sampler = 200u;
            },
            [&]( const U8 first, const U32 count, const gl46core::GLuint* textures, const gl46core::GLuint* samplers )
            {
                ++batches;
                REQUIRE( first == 1u );
                REQUIRE( count == 4u );
                const std::array<gl46core::GLuint, 4> expectedTextures{ { 0u, 20u, 30u, 0u } };
                const std::array<gl46core::GLuint, 4> expectedSamplers{ { 100u, 200u, 300u, 400u } };
                for ( size_t i = 0u; i < count; ++i )
                {
                    CHECK( textures[i] == expectedTextures[i] );
                    CHECK( samplers[i] == expectedSamplers[i] );
                }
            } );
        CHECK( batches == 1u );
    }

    TEST_CASE( "Vulkan tool enumeration handles changing counts and errors", "[render_smoke][vulkan_tools]" )
    {
        std::vector<VkPhysicalDeviceToolProperties> tools( 1u );

        SECTION( "No active tools" )
        {
            const VkResult result = EnumeratePhysicalDeviceTools(
                []( U32* count, VkPhysicalDeviceToolProperties* properties )
                {
                    CHECK( properties == nullptr );
                    *count = 0u;
                    return VK_SUCCESS;
                },
                tools );
            CHECK( result == VK_SUCCESS );
            CHECK( tools.empty() );
        }

        SECTION( "An incomplete result is retried using a fresh count" )
        {
            U32 countCalls = 0u;
            U32 dataCalls = 0u;
            const VkResult result = EnumeratePhysicalDeviceTools(
                [&]( U32* count, VkPhysicalDeviceToolProperties* properties )
                {
                    if ( properties == nullptr )
                    {
                        *count = countCalls++ == 0u ? 1u : 2u;
                        return VK_SUCCESS;
                    }

                    for ( U32 i = 0u; i < *count; ++i )
                    {
                        CHECK( properties[i].sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TOOL_PROPERTIES );
                        CHECK( properties[i].pNext == nullptr );
                    }
                    if ( dataCalls++ == 0u )
                    {
                        CHECK( *count == 1u );
                        return VK_INCOMPLETE;
                    }
                    CHECK( *count == 2u );
                    properties[0].name[0] = 'A';
                    properties[1].name[0] = 'B';
                    return VK_SUCCESS;
                },
                tools );
            REQUIRE( result == VK_SUCCESS );
            REQUIRE( tools.size() == 2u );
            CHECK( tools[0].name[0] == 'A' );
            CHECK( tools[1].name[0] == 'B' );
            CHECK( countCalls == 2u );
            CHECK( dataCalls == 2u );
        }

        SECTION( "A shrinking count keeps only the returned properties" )
        {
            const VkResult result = EnumeratePhysicalDeviceTools(
                []( U32* count, VkPhysicalDeviceToolProperties* properties )
                {
                    if ( properties == nullptr )
                    {
                        *count = 2u;
                    }
                    else
                    {
                        *count = 1u;
                    }
                    return VK_SUCCESS;
                },
                tools );
            CHECK( result == VK_SUCCESS );
            CHECK( tools.size() == 1u );
        }

        SECTION( "Repeated incomplete results are bounded" )
        {
            U32 dataCalls = 0u;
            const VkResult result = EnumeratePhysicalDeviceTools(
                [&]( U32* count, VkPhysicalDeviceToolProperties* properties )
                {
                    *count = 1u;
                    if ( properties == nullptr )
                    {
                        return VK_SUCCESS;
                    }
                    ++dataCalls;
                    return VK_INCOMPLETE;
                },
                tools );
            CHECK( result == VK_INCOMPLETE );
            CHECK( dataCalls == MAX_VULKAN_TOOL_ENUMERATION_ATTEMPTS );
            CHECK( tools.empty() );
        }

        SECTION( "Query failures and invalid returned counts do not publish partial results" )
        {
            for ( const bool invalidCount : { false, true } )
            {
                const VkResult result = EnumeratePhysicalDeviceTools(
                    [invalidCount]( U32* count, VkPhysicalDeviceToolProperties* properties )
                    {
                        if ( properties == nullptr )
                        {
                            *count = 1u;
                            return VK_SUCCESS;
                        }
                        if ( invalidCount )
                        {
                            *count = 2u;
                            return VK_SUCCESS;
                        }
                        return VK_ERROR_OUT_OF_HOST_MEMORY;
                    },
                    tools );
                CHECK( result == ( invalidCount ? VK_ERROR_UNKNOWN : VK_ERROR_OUT_OF_HOST_MEMORY ) );
                CHECK( tools.empty() );
            }
        }
    }

    TEST_CASE( "Blur passes record their constants before the draw", "[render_smoke][blur]" )
    {
        for ( const F32 direction : { 0.f, 1.f } )
        {
            CAPTURE( direction );
            PushConstantsStruct pushData{};
            pushData.data[0]._vec[0].w = 7.f;
            pushData.data[0]._vec[1].x = direction;
            pushData.data[0]._vec[1].z = 1.f;

            GFX::CommandBuffer commands;
            GFX::RecordBlurDrawCommands( commands, pushData );
            REQUIRE( commands.commands().size() == 2u );
            auto* constants = commands.commands()[0];
            REQUIRE( constants->type() == GFX::CommandType::SEND_PUSH_CONSTANTS );
            REQUIRE( commands.commands()[1]->type() == GFX::CommandType::DRAW_COMMANDS );
            const PushConstantsStruct& recorded = constants->As<GFX::SendPushConstantsCommand>()->_fastData;
            CHECK( recorded.data[0]._vec[0].w == 7.f );
            CHECK( recorded.data[0]._vec[1].x == direction );
            CHECK( recorded.data[0]._vec[1].z == 1.f );
        }
    }

    TEST_CASE( "View depth and colour passes exclude alpha-tested and translucent bins without changing shadow casters", "[renderer][render_queue]" )
    {
        using Params = RenderQueue::PopulateQueueParams;
        constexpr std::array<RenderBinType, 8u> bins{{
            RenderBinType::OPAQUE, RenderBinType::WATER, RenderBinType::TERRAIN, RenderBinType::TERRAIN_AUX,
            RenderBinType::SKY, RenderBinType::ALPHA_TESTED, RenderBinType::TRANSLUCENT, RenderBinType::IMPOSTOR
        }};
        static_assert( bins.size() == to_base( RenderBinType::COUNT ) );
        constexpr std::array<RenderStage, 4u> stages{{
            RenderStage::DISPLAY, RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW
        }};

        for ( const RenderStage stage : stages )
        {
            for ( const RenderPassType pass : { RenderPassType::PRE_PASS, RenderPassType::MAIN_PASS } )
            {
                const Params opaque = Params::ForPass( { stage, pass }, RenderBinContent::OPAQUE );
                const Params alphaTested = Params::ForPass( { stage, pass }, RenderBinContent::ALPHA_TESTED );
                for ( const RenderBinType bin : bins )
                {
                    CAPTURE( stage, pass, bin );
                    CHECK( opaque.includes( bin ) == ( bin != RenderBinType::TRANSLUCENT && bin != RenderBinType::ALPHA_TESTED ) );
                    CHECK( alphaTested.includes( bin ) == ( bin == RenderBinType::ALPHA_TESTED ) );
                }
                CHECK_FALSE( opaque.includes( RenderBinType::COUNT ) );
                CHECK_FALSE( alphaTested.includes( RenderBinType::COUNT ) );
            }

            for ( const RenderPassType pass : { RenderPassType::OIT_PASS, RenderPassType::TRANSPARENCY_PASS } )
            {
                const Params params = Params::ForPass( { stage, pass }, RenderBinContent::TRANSLUCENT );
                for ( const RenderBinType bin : bins )
                {
                    CAPTURE( stage, pass, bin );
                    CHECK( params.includes( bin ) == ( bin == RenderBinType::TRANSLUCENT ) );
                }
            }
        }

        for ( const RenderPassType pass : { RenderPassType::PRE_PASS, RenderPassType::MAIN_PASS } )
        {
            for ( const RenderBinContent content : { RenderBinContent::OPAQUE, RenderBinContent::ALPHA_TESTED, RenderBinContent::TRANSLUCENT } )
            {
                const Params params = Params::ForPass( { RenderStage::SHADOW, pass }, content );
                for ( const RenderBinType bin : bins )
                {
                    CAPTURE( pass, content, bin );
                    CHECK( params.includes( bin ) );
                }
            }
        }

        const Params all = Params::AllBins( {} );
        const Params none{ {}, 0u };
        for ( const RenderBinType bin : bins )
        {
            CHECK( all.includes( bin ) );
            CHECK_FALSE( none.includes( bin ) );
        }
        CHECK_FALSE( all.includes( RenderBinType::COUNT ) );
    }

    TEST_CASE( "Every pass has draw commands for exactly the bins it draws", "[renderer][render_queue]" )
    {
        using Params = RenderQueue::PopulateQueueParams;

        // What each pass selects when it draws. Together that has to match the bins that get draw commands.
        for ( const RenderStage stage : { RenderStage::DISPLAY, RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW, RenderStage::SHADOW } )
        {
            CAPTURE( stage );
            const auto selectedBins = [stage]( const RenderPassType pass, const RenderBinContent content )
            {
                return Params::ForPass( { stage, pass }, content )._binMask;
            };
            const U16 mainPassBins = selectedBins( RenderPassType::MAIN_PASS, RenderBinContent::OPAQUE ) |
                                     selectedBins( RenderPassType::MAIN_PASS, RenderBinContent::ALPHA_TESTED );
            CHECK( Params::DrawnBins( { stage, RenderPassType::MAIN_PASS } )._binMask == mainPassBins );
            if ( stage != RenderStage::SHADOW )
            {
                const U16 depthPassBins = HasAlphaTestedDepthPass( stage ) ? selectedBins( RenderPassType::PRE_PASS, RenderBinContent::ALPHA_TESTED ) : U16_ZERO;
                CHECK( Params::DrawnBins( { stage, RenderPassType::PRE_PASS } )._binMask ==
                       ( selectedBins( RenderPassType::PRE_PASS, RenderBinContent::OPAQUE ) | depthPassBins ) );
                for ( const RenderPassType pass : { RenderPassType::OIT_PASS, RenderPassType::TRANSPARENCY_PASS } )
                {
                    CHECK( Params::DrawnBins( { stage, pass } )._binMask == selectedBins( pass, RenderBinContent::TRANSLUCENT ) );
                }
            }
        }

        constexpr std::array<RenderPassType, 4u> passes{{
            RenderPassType::PRE_PASS, RenderPassType::MAIN_PASS, RenderPassType::OIT_PASS, RenderPassType::TRANSPARENCY_PASS
        }};
        static_assert( passes.size() == to_base( RenderPassType::COUNT ) );

        for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
        {
            const RenderBinType bin = static_cast<RenderBinType>( i );
            const bool isTranslucent = bin == RenderBinType::TRANSLUCENT;
            const bool isAlphaTested = bin == RenderBinType::ALPHA_TESTED;
            for ( const RenderStage stage : { RenderStage::DISPLAY, RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW } )
            {
                CAPTURE( stage, bin );
                CHECK( Params::DrawnBins( { stage, RenderPassType::PRE_PASS } ).includes( bin ) ==
                       ( !isTranslucent && ( !isAlphaTested || HasAlphaTestedDepthPass( stage ) ) ) );
                CHECK( Params::DrawnBins( { stage, RenderPassType::MAIN_PASS } ).includes( bin ) == !isTranslucent );
                CHECK( Params::DrawnBins( { stage, RenderPassType::OIT_PASS } ).includes( bin ) == isTranslucent );
                CHECK( Params::DrawnBins( { stage, RenderPassType::TRANSPARENCY_PASS } ).includes( bin ) == isTranslucent );
            }

            // Shadow stages draw everything in the main pass and have no transparency pass.
            CAPTURE( bin );
            CHECK( Params::DrawnBins( { RenderStage::SHADOW, RenderPassType::MAIN_PASS } ).includes( bin ) );
            CHECK_FALSE( Params::DrawnBins( { RenderStage::SHADOW, RenderPassType::OIT_PASS } ).includes( bin ) );
            CHECK_FALSE( Params::DrawnBins( { RenderStage::SHADOW, RenderPassType::TRANSPARENCY_PASS } ).includes( bin ) );
        }
    }

    TEST_CASE( "Highlighted nodes have main pass draw commands whatever their bin", "[renderer][render_queue][highlight]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        constexpr size_t BIN_COUNT = to_base( RenderBinType::COUNT );
        constexpr RenderStagePass mainPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };

        // Two nodes per bin: a plain one, then a highlighted one
        std::array<RenderPackage, BIN_COUNT * 2u> packages{};
        VisibleNodeList<> nodes{};
        nodes.reserveForAppend( packages.size() );
        for ( size_t i = 0u; i < packages.size(); ++i )
        {
            VisibleNode node{};
            node._distanceToCameraSq = to_F32( i );
            node._binType            = static_cast<RenderBinType>( i / 2u );
            node._highlightChannel   = i % 2u == 1u ? Config::Stencil::SELECTION_HIGHLIGHT_CHANNEL : Config::Stencil::NO_HIGHLIGHT_CHANNEL;
            nodes.append( node );
        }

        DrawCommandContainer commands{};
        const auto retrieve = [&]( const VisibleNode& node, const U32 baseOffset )
        {
            const U32 nodeIndex = to_U32( node._distanceToCameraSq );
            packages[nodeIndex].drawCmdOffset( baseOffset + to_U32( commands.size() ) );
            commands.emplace_back().indexCount = nodeIndex;
        };
        const U32 startOffset = Tracker::CollectCommands( 64u, 3u, commands, [&]( const U32 baseOffset )
        {
            const RenderQueue::PopulateQueueParams drawnBins = RenderQueue::PopulateQueueParams::DrawnBins( mainPass );
            for ( size_t i = 0u; i < nodes.size(); ++i )
            {
                if ( drawnBins.includes( nodes.node( i )._binType ) )
                {
                    retrieve( nodes.node( i ), baseOffset );
                }
            }
            RenderPassExecutor::VisitHighlightOnlyNodes( nodes, mainPass, [&]( const VisibleNode& node ) { retrieve( node, baseOffset ); } );
        }, [] { return size_t{ 0u }; } );

        // One command per node: only the plain translucent node goes without
        CHECK( commands.size() == packages.size() - 1u );
        for ( size_t i = 0u; i < packages.size(); ++i )
        {
            CAPTURE( i );
            const U32 offset = packages[i].drawCmdOffset();
            if ( i == to_base( RenderBinType::TRANSLUCENT ) * 2u )
            {
                CHECK( offset == RenderPackage::INVALID_CMD_OFFSET );
                continue;
            }
            REQUIRE( offset != RenderPackage::INVALID_CMD_OFFSET );
            REQUIRE( offset - startOffset < commands.size() );
            CHECK( commands[offset - startOffset].indexCount == i );
        }
    }

    TEST_CASE( "Material readiness polls every required render pass", "[renderer][render_queue][startup]" )
    {
        VisibleNode node{};
        U32 checks = 0u;
        const auto check = [&]( const bool ready )
        {
            return node.checkMaterialReadiness( [&]
            {
                ++checks;
                return ready;
            } );
        };

        CHECK_FALSE( check( false ) );
        CHECK( check( true ) );
        CHECK_FALSE( check( false ) );
        CHECK( checks == 3u );
        CHECK_FALSE( node._materialReady );

        node = {};
        CHECK( check( true ) );
        CHECK( check( true ) );
        CHECK( node._materialReady );
    }

    TEST_CASE( "Material readiness follows the bins used to prepare each pass", "[renderer][render_queue][startup]" )
    {
        using Params = RenderQueue::PopulateQueueParams;
        for ( const RenderStage stage : { RenderStage::DISPLAY, RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW } )
        {
            for ( const RenderBinType bin : { RenderBinType::OPAQUE, RenderBinType::SKY, RenderBinType::WATER, RenderBinType::ALPHA_TESTED, RenderBinType::TRANSLUCENT } )
            {
                CAPTURE( stage, bin );
                const bool translucent = bin == RenderBinType::TRANSLUCENT;
                // Alpha-tested geometry joins the depth buffer in its own pass, where the stage has one.
                const bool inPrePass = !translucent && ( bin != RenderBinType::ALPHA_TESTED || HasAlphaTestedDepthPass( stage ) );
                // The alpha-tested pass draws main pass packages, so every bin needs its main pass material.
                CHECK( Params::RequiresMaterialForPreparation( { stage, RenderPassType::MAIN_PASS }, bin, false ) );
                CHECK( Params::RequiresMaterialForPreparation( { stage, RenderPassType::PRE_PASS }, bin, true ) == inPrePass );
                CHECK_FALSE( Params::RequiresMaterialForPreparation( { stage, RenderPassType::PRE_PASS }, bin, false ) );
                // Only alpha-tested geometry without a depth pass stays out of it
                CHECK( Params::SkipsPrePass( { stage, RenderPassType::PRE_PASS }, bin, false ) == ( bin == RenderBinType::ALPHA_TESTED ) );
                CHECK_FALSE( Params::SkipsPrePass( { stage, RenderPassType::PRE_PASS }, bin, true ) );
                CHECK_FALSE( Params::SkipsPrePass( { stage, RenderPassType::MAIN_PASS }, bin, false ) );
                for ( const RenderPassType pass : { RenderPassType::OIT_PASS, RenderPassType::TRANSPARENCY_PASS } )
                {
                    CHECK( Params::RequiresMaterialForPreparation( { stage, pass }, bin, true ) == translucent );
                    CHECK_FALSE( Params::RequiresMaterialForPreparation( { stage, pass }, bin, false ) );
                }
            }
        }

        for ( const RenderBinType bin : { RenderBinType::ALPHA_TESTED, RenderBinType::TRANSLUCENT } )
        {
            CAPTURE( bin );
            CHECK( Params::RequiresMaterialForPreparation( { RenderStage::SHADOW, RenderPassType::MAIN_PASS }, bin, true ) );
            CHECK( Params::RequiresMaterialForPreparation( { RenderStage::SHADOW, RenderPassType::PRE_PASS }, bin, true ) );
        }
    }

    TEST_CASE( "Only nodes with prepared main-pass draws reach later passes", "[renderer][render_queue][startup]" )
    {
        VisibleNodeList<VisibleNode> nodes{};
        nodes.reserveForAppend( 4u );
        for ( U32 i = 0u; i < 4u; ++i )
        {
            VisibleNode node{};
            node._distanceToCameraSq = to_F32( i );
            nodes.append( node );
        }

        CHECK( nodes.node( 0u ).prepareDraw( [] { return true; } ) );
        CHECK_FALSE( nodes.node( 1u ).prepareDraw( [] { return false; } ) );
        CHECK( nodes.node( 2u ).prepareDraw( [] { return true; } ) );
        CHECK( nodes.node( 3u ).prepareDraw( [] { return true; } ) );
        CHECK_FALSE( nodes.node( 3u ).prepareDraw( [] { return false; } ) );

        nodes.removeIf( []( const VisibleNode& node ) { return !node._drawPrepared; } );
        REQUIRE( nodes.size() == 2u );
        CHECK( nodes.node( 0u )._distanceToCameraSq == 0.f );
        CHECK( nodes.node( 1u )._distanceToCameraSq == 2.f );
        CHECK( nodes.node( 0u )._drawPrepared );
        CHECK( nodes.node( 1u )._drawPrepared );

        nodes.removeIf( []( const VisibleNode& ) { return true; } );
        CHECK( nodes.size() == 0u );
        nodes.removeIf( []( const VisibleNode& ) { return true; } );
        CHECK( nodes.size() == 0u );
    }

    TEST_CASE( "OIT composition selects the destination and sample-count variant", "[render_smoke][oit]" )
    {
        using Variant = RenderPassExecutor::OITCompositionVariant;
        CHECK( RenderPassExecutor::SelectOITCompositionVariant( false, false ) == Variant::COLOUR );
        CHECK( RenderPassExecutor::SelectOITCompositionVariant( false, true ) == Variant::COLOUR_MSAA );
        CHECK( RenderPassExecutor::SelectOITCompositionVariant( true, false ) == Variant::COLOUR_NORMALS );
        CHECK( RenderPassExecutor::SelectOITCompositionVariant( true, true ) == Variant::COLOUR_NORMALS_MSAA );
    }

    TEST_CASE( "OIT accumulation marks covered samples and the composite tests only that bit", "[renderer][oit][stencil]" )
    {
        RenderStateBlock mark{};
        RenderPassExecutor::ConfigureOITCoverageMark( mark );
        CHECK( mark._stencilEnabled );
        CHECK( mark._stencilFunc == ComparisonFunction::ALWAYS );
        CHECK( mark._stencilPassOp == StencilOperation::REPLACE );
        CHECK( mark._stencilZFailOp == StencilOperation::KEEP );
        CHECK( mark._stencilFailOp == StencilOperation::KEEP );
        CHECK( mark._stencilRef == Config::Stencil::OIT_COVERAGE_BIT );
        CHECK( mark._stencilWriteMask == Config::Stencil::OIT_COVERAGE_BIT );

        RenderStateBlock composite{};
        RenderPassExecutor::ConfigureOITCompositeStencilTest( composite );
        CHECK( composite._stencilEnabled );
        CHECK( composite._stencilFunc == ComparisonFunction::EQUAL );
        CHECK( composite._stencilRef == Config::Stencil::OIT_COVERAGE_BIT );
        CHECK( composite._stencilMask == Config::Stencil::OIT_COVERAGE_BIT );
        CHECK( composite._stencilWriteMask == 0u );
        CHECK( composite._stencilPassOp == StencilOperation::KEEP );
    }

    TEST_CASE( "Highlight outlines surround marked nodes in any draw order", "[renderer][highlight][stencil]" )
    {
        const auto draw = []( const RenderStateBlock& state, U32& stencil )
        {
            REQUIRE( state._stencilEnabled );
            const U32 ref = state._stencilRef & state._stencilMask;
            const U32 current = stencil & state._stencilMask;
            const bool pass = state._stencilFunc == ComparisonFunction::GREATER ? ref > current
                            : state._stencilFunc == ComparisonFunction::GEQUAL  ? ref >= current
                                                                                : ref == current;
            if ( pass && state._stencilPassOp == StencilOperation::REPLACE )
            {
                stencil = (stencil & ~state._stencilWriteMask) | (state._stencilRef & state._stencilWriteMask);
            }
            return pass;
        };
        const auto filled = [&draw]( U32 stencil )
        {
            U8 result = Config::Stencil::NO_HIGHLIGHT_CHANNEL;
            for ( U8 channel = 1u; channel < Config::Stencil::HIGHLIGHT_CHANNEL_COUNT; ++channel )
            {
                RenderStateBlock fill{};
                RenderPassExecutor::ConfigureHighlightFill( fill, channel );
                if ( draw( fill, stencil ) )
                {
                    CHECK( result == Config::Stencil::NO_HIGHLIGHT_CHANNEL );
                    result = channel;
                }
            }
            return result;
        };

        for ( const U32 initial : { 0x00u, 0x05u, 0x80u, 0x8Fu } )
        {
            CHECK( filled( initial ) == Config::Stencil::NO_HIGHLIGHT_CHANNEL );

            for ( U8 low = 1u; low < Config::Stencil::HIGHLIGHT_CHANNEL_COUNT; ++low )
            {
                for ( U8 high = low; high < Config::Stencil::HIGHLIGHT_CHANNEL_COUNT; ++high )
                {
                    std::array<RenderStateBlock, 2> marks{};
                    std::array<RenderStateBlock, 2> outlines{};
                    RenderPassExecutor::ConfigureHighlightMark( marks[0], low );
                    RenderPassExecutor::ConfigureHighlightMark( marks[1], high );
                    RenderPassExecutor::ConfigureHighlightOutline( outlines[0], low );
                    RenderPassExecutor::ConfigureHighlightOutline( outlines[1], high );

                    for ( const size_t first : { 0u, 1u } )
                    {
                        const size_t second = 1u - first;

                        U32 inside = initial;
                        draw( marks[first], inside );
                        draw( marks[second], inside );
                        draw( outlines[first], inside );
                        draw( outlines[second], inside );
                        CHECK( filled( inside ) == Config::Stencil::NO_HIGHLIGHT_CHANNEL );

                        U32 edges = initial;
                        draw( outlines[first], edges );
                        draw( outlines[second], edges );
                        CHECK( filled( edges ) == high );

                        U32 higherInside = initial;
                        draw( marks[1], higherInside );
                        draw( outlines[first], higherInside );
                        draw( outlines[second], higherInside );
                        CHECK( filled( higherInside ) == Config::Stencil::NO_HIGHLIGHT_CHANNEL );

                        U32 interleaved = initial;
                        draw( marks[first], interleaved );
                        draw( outlines[first], interleaved );
                        draw( marks[second], interleaved );
                        draw( outlines[second], interleaved );
                        CHECK( filled( interleaved ) == Config::Stencil::NO_HIGHLIGHT_CHANNEL );

                        U32 lateMark = initial;
                        draw( outlines[first], lateMark );
                        draw( marks[second], lateMark );
                        CHECK( filled( lateMark ) == ((first == 1u && high > low) ? high : Config::Stencil::NO_HIGHLIGHT_CHANNEL) );

                        for ( const U32 result : { inside, edges, higherInside, interleaved, lateMark } )
                        {
                            CHECK( (result & Config::Stencil::GAME_BITS_MASK) == (initial & Config::Stencil::GAME_BITS_MASK) );
                        }
                    }
                }
            }
        }
    }

    TEST_CASE( "Selection outranks hover and hover outranks team outlines", "[renderer][highlight]" )
    {
        constexpr U8 TEAM = Config::Stencil::TEAM_HIGHLIGHT_CHANNEL_COUNT;
        CHECK( SelectionComponent::PickHighlightChannel( false, false, Config::Stencil::NO_HIGHLIGHT_CHANNEL ) == Config::Stencil::NO_HIGHLIGHT_CHANNEL );
        CHECK( SelectionComponent::PickHighlightChannel( false, false, TEAM ) == TEAM );
        CHECK( SelectionComponent::PickHighlightChannel( false, true, TEAM ) == Config::Stencil::HOVER_HIGHLIGHT_CHANNEL );
        CHECK( SelectionComponent::PickHighlightChannel( true, true, TEAM ) == Config::Stencil::SELECTION_HIGHLIGHT_CHANNEL );
    }

    TEST_CASE( "Vulkan MSAA state defaults to per-pixel shading", "[render_smoke][pipeline][msaa]" )
    {
        constexpr std::array<VkSampleCountFlagBits, 4> sampleCounts{{ VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_2_BIT,
                                                                    VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_8_BIT }};
        for ( const VkSampleCountFlagBits sampleCount : sampleCounts )
        {
            const VkPipelineMultisampleStateCreateInfo state = vk::pipelineMultisampleStateCreateInfo( sampleCount );
            CHECK( state.sType == VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO );
            CHECK( state.rasterizationSamples == sampleCount );
            CHECK( state.sampleShadingEnable == VK_FALSE );
            CHECK( state.minSampleShading == 0.f );
        }
    }

    TEST_CASE( "Vulkan pipeline variants retain the complete rendering signature", "[render_smoke][pipeline]" )
    {
        std::array<VkFormat, 2> colourFormats{ VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM };
        VkPipelineRenderingCreateInfo info{ .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
        info.colorAttachmentCount = to_U32( colourFormats.size() );
        info.pColorAttachmentFormats = colourFormats.data();

        const VKRenderingSignature base = VKRenderingSignature::From( info, 1u );
        CHECK( base._colourAttachmentCount == 2u );
        CHECK( base._colourFormats[0] == colourFormats[0] );
        CHECK( base._colourFormats[1] == colourFormats[1] );
        CHECK( base._depthFormat == VK_FORMAT_UNDEFINED );
        CHECK( base._stencilFormat == VK_FORMAT_UNDEFINED );

        info.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
        const VKRenderingSignature depth = VKRenderingSignature::From( info, 1u );
        CHECK( depth != base );
        info.stencilAttachmentFormat = VK_FORMAT_S8_UINT;
        CHECK( VKRenderingSignature::From( info, 1u ) != depth );
        info.stencilAttachmentFormat = VK_FORMAT_UNDEFINED;
        info.viewMask = 3u;
        CHECK( VKRenderingSignature::From( info, 1u ) != depth );
        info.viewMask = 0u;
        CHECK( VKRenderingSignature::From( info, 4u ) != depth );
        info.colorAttachmentCount = 1u;
        CHECK( VKRenderingSignature::From( info, 1u ) != depth );
        info.colorAttachmentCount = 2u;
        colourFormats[0] = VK_FORMAT_R8G8B8A8_UNORM;
        CHECK( VKRenderingSignature::From( info, 1u ) != depth );
        CHECK( depth._colourFormats[0] == VK_FORMAT_R16G16B16A16_SFLOAT );

        struct CollidingHash
        {
            size_t operator()( const VKPipelineCacheKey& ) const noexcept { return 0u; }
        };
        hashMap<VKPipelineCacheKey, U32, CollidingHash> variants;
        const VKPipelineCacheKey colourOnly{ ._pipelineStateHash = 42u, ._rendering = base };
        const VKPipelineCacheKey withDepth{ ._pipelineStateHash = 42u, ._rendering = depth };
        variants[colourOnly] = 1u;
        variants[withDepth] = 2u;
        REQUIRE( variants.size() == 2u );
        CHECK( variants[colourOnly] == 1u );
        CHECK( variants[withDepth] == 2u );
        CHECK( VKPipelineCacheKeyHash{}( colourOnly ) == VKPipelineCacheKeyHash{}( colourOnly ) );
    }

    TEST_CASE( "Vulkan pipeline keys share dynamic state without merging baked state", "[render_smoke][pipeline]" )
    {
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        const Pipeline baseline{ descriptor };
        VKRenderingSignature rendering{};
        rendering._sampleCount = 1u;
        const VKPipelineCacheKey baseKey = VKPipelineCacheKey::From( baseline, rendering );

        std::array<PipelineDescriptor, 18u> dynamicStates;
        dynamicStates.fill( descriptor );
        dynamicStates[0]._stateBlock._cullMode = CullMode::NONE;
        dynamicStates[1]._stateBlock._frontFaceCCW = false;
        dynamicStates[2]._stateBlock._scissorTestEnabled = true;
        dynamicStates[3]._stateBlock._depthTestEnabled = false;
        dynamicStates[4]._stateBlock._depthWriteEnabled = false;
        dynamicStates[5]._stateBlock._zFunc = ComparisonFunction::LESS;
        dynamicStates[6]._stateBlock._zBias = 1.f;
        dynamicStates[7]._stateBlock._zUnits = 1.f;
        dynamicStates[8]._stateBlock._stencilEnabled = true;
        dynamicStates[9]._stateBlock._stencilRef = 7u;
        dynamicStates[10]._stateBlock._stencilMask = 7u;
        dynamicStates[11]._stateBlock._stencilWriteMask = 7u;
        dynamicStates[12]._stateBlock._stencilFailOp = StencilOperation::REPLACE;
        dynamicStates[13]._stateBlock._stencilPassOp = StencilOperation::REPLACE;
        dynamicStates[14]._stateBlock._stencilZFailOp = StencilOperation::REPLACE;
        dynamicStates[15]._stateBlock._stencilFunc = ComparisonFunction::ALWAYS;
        dynamicStates[16]._stateBlock._primitiveRestartEnabled = true;
        dynamicStates[17]._stateBlock._rasterizationEnabled = false;
        for ( size_t i = 0u; i < dynamicStates.size(); ++i )
        {
            CAPTURE( i );
            const Pipeline changed{ dynamicStates[i] };
            CHECK( changed.stateHash() != baseline.stateHash() );
            CHECK( VKPipelineCacheKey::From( changed, rendering ) == baseKey );
        }

        PipelineDescriptor changedColour = descriptor;
        changedColour._stateBlock._colourWrite.b[0] = false;
        const Pipeline colourPipeline{ changedColour };
        CHECK( colourPipeline.stateHash() != baseline.stateHash() );
        CHECK( VKPipelineCacheKey::From( colourPipeline, rendering ) != baseKey );

        PipelineDescriptor changedBlend = descriptor;
        changedBlend._blendStates._settings[0].enabled( true );
        const Pipeline blendPipeline{ changedBlend };
        CHECK( blendPipeline.stateHash() != baseline.stateHash() );
        CHECK( VKPipelineCacheKey::From( blendPipeline, rendering ) != baseKey );

        std::array<PipelineDescriptor, 7u> bakedStates;
        bakedStates.fill( descriptor );
        bakedStates[0]._primitiveTopology = PrimitiveTopology::LINES;
        bakedStates[1]._stateBlock._fillMode = FillMode::WIREFRAME;
        bakedStates[2]._stateBlock._tessControlPoints = 3u;
        bakedStates[3]._multiSampleCount = 4u;
        bakedStates[4]._alphaToCoverage = true;
        bakedStates[5]._shaderProgramHandle = Handle<ShaderProgram>{ ._generation = 1u, ._index = 1u };
        bakedStates[6]._vertexFormat._attributes[0]._strideInBytes = 4u;
        bakedStates[6]._vertexFormat._attributes[0]._dataType = GFXDataFormat::FLOAT_32;
        for ( size_t i = 0u; i < bakedStates.size(); ++i )
        {
            CAPTURE( i );
            const Pipeline changed{ bakedStates[i] };
            CHECK( VKPipelineCacheKey::From( changed, rendering ) != baseKey );
        }
        PipelineDescriptor movedAttribute = descriptor;
        movedAttribute._vertexFormat._attributes[1] = bakedStates[6]._vertexFormat._attributes[0];
        CHECK( GetHash( movedAttribute ) != GetHash( bakedStates[6] ) );
        CHECK( Pipeline{ movedAttribute }.vertexFormatHash() != Pipeline{ bakedStates[6] }.vertexFormatHash() );
        CHECK( descriptor != bakedStates[4] );
        CHECK_FALSE( descriptor == bakedStates[4] );

        rendering._depthFormat = VK_FORMAT_D32_SFLOAT;
        CHECK( VKPipelineCacheKey::From( baseline, rendering ) != baseKey );
    }

    TEST_CASE( "Vulkan stencil state is reissued across disable and enable transitions", "[render_smoke][pipeline]" )
    {
        VKPerWindowState::VKDynamicState state{};
        CHECK( state.needsStencilTestUpdate( false ) );
        CHECK( state.needsStencilTestUpdate( true ) );
        CHECK( state.needsStencilValuesReset() );

        state._isSet = true;
        CHECK_FALSE( state.needsStencilTestUpdate( false ) );
        CHECK( state.needsStencilTestUpdate( true ) );
        CHECK( state.needsStencilValuesReset() );

        state._block._stencilEnabled = true;
        CHECK( state.needsStencilTestUpdate( false ) );
        CHECK_FALSE( state.needsStencilTestUpdate( true ) );
        CHECK_FALSE( state.needsStencilValuesReset() );

        state._block._stencilEnabled = false;
        state._block._stencilMask = 7u;
        CHECK( state.needsStencilTestUpdate( true ) );
        CHECK( state.needsStencilValuesReset() );
    }

    TEST_CASE( "Render state block stencil state round-trips through XML", "[renderer][pipeline][stencil]" )
    {
        RenderStateBlock saved{};
        saved._stencilEnabled = true;
        saved._stencilFunc = ComparisonFunction::EQUAL;
        saved._stencilFailOp = StencilOperation::ZERO;
        saved._stencilZFailOp = StencilOperation::INCR;
        saved._stencilPassOp = StencilOperation::REPLACE;
        saved._stencilRef = 5u;
        saved._stencilMask = 0xF0u;
        saved._stencilWriteMask = 0x0Fu;

        XML::Document tree;
        const XML::Node state = tree.root().appendChild( "state" );
        SaveToXML( saved, state );

        RenderStateBlock loaded{};
        LoadFromXML( state, loaded );
        CHECK( loaded._stencilFailOp == StencilOperation::ZERO );
        CHECK( loaded._stencilZFailOp == StencilOperation::INCR );
        CHECK( loaded._stencilPassOp == StencilOperation::REPLACE );
        CHECK( loaded == saved );
    }

    TEST_CASE( "Every render state field is compared, copied and saved", "[renderer][pipeline]" )
    {
        RenderStateBlock changed{};
        // Names every field, so a new one fails to compile here until ForEachField in RenderStateBlock.cpp has it too
        auto& [colourWrite, zBias, zUnits, tessControlPoints, stencilRef, stencilMask, stencilWriteMask,
               zFunc, stencilFailOp, stencilPassOp, stencilZFailOp, stencilFunc, cullMode, fillMode,
               frontFaceCCW, scissorTestEnabled, depthTestEnabled, depthWriteEnabled, stencilEnabled,
               primitiveRestartEnabled, rasterizationEnabled] = changed;
        colourWrite.b[2]        = U8_ZERO;
        zBias                   = 1.f;
        zUnits                  = 2.f;
        tessControlPoints       = 3u;
        stencilRef              = 4u;
        stencilMask             = 5u;
        stencilWriteMask        = 6u;
        zFunc                   = ComparisonFunction::GREATER;
        stencilFailOp           = StencilOperation::ZERO;
        stencilPassOp           = StencilOperation::REPLACE;
        stencilZFailOp          = StencilOperation::INCR;
        stencilFunc             = ComparisonFunction::ALWAYS;
        cullMode                = CullMode::FRONT;
        fillMode                = FillMode::WIREFRAME;
        frontFaceCCW            = !frontFaceCCW;
        scissorTestEnabled      = !scissorTestEnabled;
        depthTestEnabled        = !depthTestEnabled;
        depthWriteEnabled       = !depthWriteEnabled;
        stencilEnabled          = !stencilEnabled;
        primitiveRestartEnabled = !primitiveRestartEnabled;
        rasterizationEnabled    = !rasterizationEnabled;

        const U32 fields = ChangedFields( changed, RenderStateBlock{} );
        RenderStateBlock copied{};
        CopyFields( changed, fields, copied );
        CHECK( copied == changed );
        CHECK( FieldAt( changed, &colourWrite.b[3] ) == FieldAt( changed, &colourWrite ) );
        CHECK( FieldAt( changed, &cullMode ) == ChangedFields( RenderStateBlock{ ._cullMode = CullMode::FRONT }, RenderStateBlock{} ) );

        XML::Document tree;
        const XML::Node state = tree.root().appendChild( "state" );
        SaveToXML( changed, state );
        RenderStateBlock loaded{};
        CHECK( LoadFromXML( state, loaded ) == fields );
        CHECK( loaded == changed );
    }

    TEST_CASE( "Vulkan depth-stencil views attach both aspects and sample depth only", "[renderer][render_target][stencil]" )
    {
        TextureDescriptor depthStencil{};
        depthStencil._packing = GFXImagePacking::DEPTH_STENCIL;
        CHECK( vkTexture::GetViewAspectFlags( depthStencil, ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT ) == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) );
        CHECK( vkTexture::GetViewAspectFlags( depthStencil, ImageUsage::SHADER_READ ) == VK_IMAGE_ASPECT_DEPTH_BIT );
        CHECK( vkTexture::GetViewAspectFlags( depthStencil, ImageUsage::RT_DEPTH_ATTACHMENT ) == VK_IMAGE_ASPECT_DEPTH_BIT );

        TextureDescriptor depth{};
        depth._packing = GFXImagePacking::DEPTH;
        CHECK( vkTexture::GetViewAspectFlags( depth, ImageUsage::RT_DEPTH_ATTACHMENT ) == VK_IMAGE_ASPECT_DEPTH_BIT );
        CHECK( vkTexture::GetViewAspectFlags( depth, ImageUsage::SHADER_READ ) == VK_IMAGE_ASPECT_DEPTH_BIT );

        TextureDescriptor colour{};
        CHECK( vkTexture::GetViewAspectFlags( colour, ImageUsage::SHADER_READ ) == VK_IMAGE_ASPECT_COLOR_BIT );
    }

    TEST_CASE( "Render state block hash accepts negative depth bias and units", "[renderer][pipeline]" )
    {
        RenderStateBlock positive{};
        positive._zBias = 2.f;
        positive._zUnits = 1.f;

        RenderStateBlock negative{};
        negative._zBias = -2.f;
        negative._zUnits = -1.f;

        RenderStateBlock negativeCopy = negative;

        CHECK( GetHash( negative ) == GetHash( negativeCopy ) );
        CHECK( GetHash( negative ) != GetHash( positive ) );
        CHECK( GetHash( negative ) != GetHash( RenderStateBlock{} ) );

        PipelineDescriptor positiveDescriptor{};
        positiveDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        positiveDescriptor._stateBlock = positive;
        PipelineDescriptor negativeDescriptor = positiveDescriptor;
        negativeDescriptor._stateBlock = negative;

        const Pipeline positivePipeline{ positiveDescriptor };
        const Pipeline negativePipeline{ negativeDescriptor };
        CHECK( negativePipeline.stateHash() != positivePipeline.stateHash() );
    }

    TEST_CASE( "Pipelines of different shader programs never share a key", "[render_smoke][pipeline]" )
    {
        // A reloaded program often takes a slot near a released one, whose pipelines stay in the cache
        std::unordered_set<size_t> descriptorKeys;
        std::unordered_set<size_t> compiledKeys;
        std::unordered_set<size_t> stateKeys;
        size_t pipelineCount = 0u;

        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        for ( const U8 sampleCount : { to_U8( 0u ), to_U8( 4u ) } )
        {
            descriptor._multiSampleCount = sampleCount;
            for ( U32 generation = 0u; generation < 4u; ++generation )
            {
                for ( U32 index = 0u; index < 512u; ++index )
                {
                    descriptor._shaderProgramHandle = Handle<ShaderProgram>{ ._generation = generation, ._index = index };
                    const Pipeline pipeline{ descriptor };
                    descriptorKeys.insert( GetHash( descriptor ) );
                    compiledKeys.insert( pipeline.compiledPipelineHash() );
                    stateKeys.insert( pipeline.stateHash() );
                    ++pipelineCount;
                }
            }
        }

        CHECK( descriptorKeys.size() == pipelineCount );
        CHECK( compiledKeys.size() == pipelineCount );
        CHECK( stateKeys.size() == pipelineCount );
    }

    TEST_CASE( "Vulkan rebinds retained graphics pipelines when pass compatibility changes", "[render_smoke][pipeline]" )
    {
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        const Pipeline logicalPipeline{ descriptor };
        VKStateTracker tracker{};
        tracker._logicalPipeline = &logicalPipeline;
        tracker._pipeline._bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        tracker._renderingSignature._sampleCount = 1u;
        tracker._boundRenderingSignature = tracker._renderingSignature;
        CHECK_FALSE( tracker.needsGraphicsPipelineRebind() );

        // The same signature may be retained when a deferred draw reaches a non-skippable target.
        CHECK( tracker.needsGraphicsPipelineRebind( true ) );

        tracker._renderingSignature._depthFormat = VK_FORMAT_D32_SFLOAT;
        CHECK( tracker.needsGraphicsPipelineRebind() );
        tracker._boundRenderingSignature = tracker._renderingSignature;
        CHECK_FALSE( tracker.needsGraphicsPipelineRebind() );
        tracker._renderingSignature._sampleCount = 4u;
        CHECK( tracker.needsGraphicsPipelineRebind() );
        tracker._pipeline._bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
        CHECK_FALSE( tracker.needsGraphicsPipelineRebind() );
        tracker._pipeline._bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        tracker._logicalPipeline = nullptr;
        CHECK_FALSE( tracker.needsGraphicsPipelineRebind() );
    }

    TEST_CASE( "Vulkan wireframe pipelines are built on demand for triangle topologies only", "[render_smoke][pipeline]" )
    {
        const CompiledPipeline fresh{};
        CHECK( fresh._vkPipelineWireframe == VK_NULL_HANDLE );
        CHECK_FALSE( fresh._wireframeBuildFailed );

        for ( U8 i = 0u; i < to_base( PrimitiveTopology::COUNT ); ++i )
        {
            const PrimitiveTopology topology = static_cast<PrimitiveTopology>(i);
            const bool isTriangleTopology = topology == PrimitiveTopology::TRIANGLES ||
                                            topology == PrimitiveTopology::TRIANGLE_STRIP ||
                                            topology == PrimitiveTopology::TRIANGLE_FAN ||
                                            topology == PrimitiveTopology::TRIANGLES_ADJACENCY ||
                                            topology == PrimitiveTopology::TRIANGLE_STRIP_ADJACENCY;

            INFO( "Topology " << to_U32( i ) );
            CHECK( SupportsWireframeVariant( VK_PIPELINE_BIND_POINT_GRAPHICS, topology ) == isTriangleTopology );
            CHECK_FALSE( SupportsWireframeVariant( VK_PIPELINE_BIND_POINT_COMPUTE, topology ) );
        }
    }

    TEST_CASE( "Vulkan buffer bindings track each recording and window independently", "[render_smoke][vulkan_bindings]" )
    {
        const VkBuffer bufferA = std::bit_cast<VkBuffer>( U64{ 1u } );
        const VkBuffer bufferB = std::bit_cast<VkBuffer>( U64{ 2u } );
        VKPerWindowState mainWindow{};
        VKPerWindowState nestedWindow{};
        VKBufferBindingState& main = mainWindow._bufferBindings;
        VKBufferBindingState& nested = nestedWindow._bufferBindings;

        CHECK( main.updateVertexBinding( 0u, bufferA, 0u ) );
        CHECK_FALSE( main.updateVertexBinding( 0u, bufferA, 0u ) );
        CHECK( main.updateVertexBinding( 1u, bufferA, 0u ) );
        CHECK_FALSE( main.updateVertexBinding( 0u, bufferA, 0u ) );
        CHECK( main.updateVertexBinding( 0u, bufferA, 64u ) );
        CHECK_FALSE( main.updateVertexBinding( 0u, bufferA, 64u ) );
        CHECK( main.updateVertexBinding( 0u, bufferB, 64u ) );
        CHECK_FALSE( main.updateVertexBinding( 0u, bufferB, 64u ) );

        CHECK( main.updateIndexBinding( bufferA, 0u, VK_INDEX_TYPE_UINT16 ) );
        CHECK_FALSE( main.updateIndexBinding( bufferA, 0u, VK_INDEX_TYPE_UINT16 ) );
        CHECK( main.updateIndexBinding( bufferA, 64u, VK_INDEX_TYPE_UINT16 ) );
        CHECK( main.updateIndexBinding( bufferA, 64u, VK_INDEX_TYPE_UINT32 ) );
        CHECK( main.updateIndexBinding( bufferB, 64u, VK_INDEX_TYPE_UINT32 ) );
        CHECK_FALSE( main.updateIndexBinding( bufferB, 64u, VK_INDEX_TYPE_UINT32 ) );

        CHECK( nested.updateVertexBinding( 0u, bufferB, 64u ) );
        CHECK( nested.updateIndexBinding( bufferB, 64u, VK_INDEX_TYPE_UINT32 ) );
        CHECK_FALSE( main.updateVertexBinding( 0u, bufferB, 64u ) );
        CHECK_FALSE( main.updateIndexBinding( bufferB, 64u, VK_INDEX_TYPE_UINT32 ) );

        const U16 untrackedBinding = to_U16( to_base( AttribLocation::COUNT ) );
        CHECK( main.updateVertexBinding( untrackedBinding, bufferA, 0u ) );
        CHECK( main.updateVertexBinding( untrackedBinding, bufferA, 0u ) );
        CHECK_FALSE( main.updateVertexBinding( 0u, bufferB, 64u ) );

        main.reset();
        CHECK( main.updateVertexBinding( 0u, bufferB, 64u ) );
        CHECK( main.updateIndexBinding( bufferB, 64u, VK_INDEX_TYPE_UINT32 ) );
        CHECK_FALSE( nested.updateVertexBinding( 0u, bufferB, 64u ) );
        CHECK_FALSE( nested.updateIndexBinding( bufferB, 64u, VK_INDEX_TYPE_UINT32 ) );
    }

    TEST_CASE( "OpenGL uniform-only descriptor updates preserve other bindings", "[render_smoke][opengl_bindings]" )
    {
        using Scope = GLDescriptorUpdateScope;
        for ( U8 flags = 0u; flags < 16u; ++flags )
        {
            const bool descriptorDirty = ( flags & 1u ) != 0u;
            const bool fallbackChanged = ( flags & 2u ) != 0u;
            const bool perDraw = ( flags & 4u ) != 0u;
            const bool uniformsChanged = ( flags & 8u ) != 0u;
            const Scope expected = descriptorDirty || fallbackChanged ? Scope::ALL :
                                   perDraw && uniformsChanged ? Scope::UNIFORM_BUFFERS : Scope::NONE;
            CAPTURE( flags );
            CHECK( SelectGLDescriptorUpdateScope( descriptorDirty, fallbackChanged, perDraw, uniformsChanged ) == expected );
        }

        for ( const DescriptorSetBindingType type : {
                  DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER, DescriptorSetBindingType::IMAGE,
                  DescriptorSetBindingType::UNIFORM_BUFFER_STATIC, DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC,
                  DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC, DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC,
                  DescriptorSetBindingType::INDIRECT_BUFFER, DescriptorSetBindingType::COUNT } )
        {
            CAPTURE( to_base( type ) );
            CHECK_FALSE( ShouldUpdateGLDescriptor( Scope::NONE, type ) );
            CHECK( ShouldUpdateGLDescriptor( Scope::ALL, type ) );
            const bool expected = type == DescriptorSetBindingType::UNIFORM_BUFFER_STATIC ||
                                  type == DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC ||
                                  type == DescriptorSetBindingType::COUNT;
            CHECK( ShouldUpdateGLDescriptor( Scope::UNIFORM_BUFFERS, type ) == expected );
        }
    }

    TEST_CASE( "Vulkan push descriptors update only changed slots within a recording and layout", "[render_smoke][vulkan_bindings]" )
    {
        const VkPipelineLayout layoutA = std::bit_cast<VkPipelineLayout>( U64{ 1u } );
        const VkPipelineLayout layoutB = std::bit_cast<VkPipelineLayout>( U64{ 2u } );
        const VkBuffer bufferA = std::bit_cast<VkBuffer>( U64{ 3u } );
        const VkBuffer bufferB = std::bit_cast<VkBuffer>( U64{ 4u } );
        const VkImageView viewA = std::bit_cast<VkImageView>( U64{ 5u } );
        const VkImageView viewB = std::bit_cast<VkImageView>( U64{ 6u } );
        const VkSampler samplerA = std::bit_cast<VkSampler>( U64{ 7u } );
        const VkSampler samplerB = std::bit_cast<VkSampler>( U64{ 8u } );

        VKDescriptorSlotState buffer{};
        buffer._type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        buffer._bufferInfo = { bufferA, 16u, 32u };
        VKDescriptorSlotState image{};
        image._type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        image._imageInfo = { samplerA, viewA, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL };

        VKPushDescriptorState graphics{};
        VKPushDescriptorState compute{};
        REQUIRE( graphics.needsUpdate( layoutA, 1u ) );
        graphics.beginUpdate( layoutA );
        CHECK( graphics.updateSlot( 0u, buffer ) );
        CHECK( graphics.updateSlot( 1u, image ) );
        graphics.finishUpdate( 1u );
        CHECK_FALSE( graphics.needsUpdate( layoutA, 1u ) );
        CHECK( graphics.needsUpdate( layoutA, 2u ) );

        graphics.beginUpdate( layoutA );
        CHECK_FALSE( graphics.updateSlot( 0u, buffer ) );
        CHECK_FALSE( graphics.updateSlot( 1u, image ) );
        graphics.finishUpdate( 2u );

        VKDescriptorSlotState changed = buffer;
        changed._bufferInfo.buffer = bufferB;
        CHECK( graphics.updateSlot( 0u, changed ) );
        changed._bufferInfo.offset += 1u;
        CHECK( graphics.updateSlot( 0u, changed ) );
        changed._bufferInfo.range += 1u;
        CHECK( graphics.updateSlot( 0u, changed ) );
        changed._type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        CHECK( graphics.updateSlot( 0u, changed ) );
        CHECK_FALSE( graphics.updateSlot( 0u, changed ) );
        CHECK_FALSE( graphics.updateSlot( 1u, image ) );

        changed = image;
        changed._imageInfo.sampler = samplerB;
        CHECK( graphics.updateSlot( 1u, changed ) );
        changed._imageInfo.imageView = viewB;
        CHECK( graphics.updateSlot( 1u, changed ) );
        changed._imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        CHECK( graphics.updateSlot( 1u, changed ) );
        changed._type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        CHECK( graphics.updateSlot( 1u, changed ) );
        CHECK_FALSE( graphics.updateSlot( 1u, changed ) );

        compute.beginUpdate( layoutA );
        CHECK( compute.updateSlot( 0u, buffer ) );
        CHECK( compute.updateSlot( 1u, image ) );
        compute.finishUpdate( 2u );
        CHECK_FALSE( graphics.updateSlot( 1u, changed ) );

        CHECK( graphics.needsUpdate( layoutB, 2u ) );
        graphics.beginUpdate( layoutB );
        CHECK( graphics.updateSlot( 0u, buffer ) );
        CHECK( graphics.updateSlot( 1u, image ) );
        graphics.finishUpdate( 2u );
        CHECK_FALSE( graphics.needsUpdate( layoutB, 2u ) );
        CHECK_FALSE( compute.updateSlot( 0u, buffer ) );
        CHECK_FALSE( compute.updateSlot( 1u, image ) );

        graphics.beginUpdate( layoutA );
        CHECK( graphics.updateSlot( 0u, buffer ) );
        CHECK( graphics.updateSlot( 1u, image ) );
        graphics.finishUpdate( 2u );
        graphics = {};
        CHECK( graphics.needsUpdate( layoutA, 2u ) );
        graphics.beginUpdate( layoutA );
        CHECK( graphics.updateSlot( 0u, buffer ) );
        CHECK( graphics.updateSlot( 1u, image ) );
    }

    TEST_CASE( "FontStash vertex format matches its uploaded vertices", "[render_smoke][font]" )
    {
        const AttributeMap format = CreateFontVertexFormat();
        REQUIRE( format._vertexBindings.size() == 1u );
        CHECK( format._vertexBindings[0]._bufferBindIndex == 0u );
        CHECK( format._vertexBindings[0]._strideInBytes == sizeof( FONSvert ) );

        AttributeFlags shaderInputs{};
        shaderInputs[to_base( AttribLocation::POSITION )] = true;
        shaderInputs[to_base( AttribLocation::TEXCOORD )] = true;
        shaderInputs[to_base( AttribLocation::COLOR )] = true;
        const VertexInputDescription input = getVertexDescription( format, shaderInputs );
        REQUIRE( input.bindings.size() == 1u );
        CHECK( input.bindings[0].binding == 0u );
        CHECK( input.bindings[0].stride == sizeof( FONSvert ) );
        CHECK( input.bindings[0].inputRate == VK_VERTEX_INPUT_RATE_VERTEX );
        REQUIRE( input.attributes.size() == 3u );

        const auto checkAttribute = []( const VkVertexInputAttributeDescription& attribute,
                                        const AttribLocation location, const VkFormat type, const size_t offset )
        {
            CHECK( attribute.binding == 0u );
            CHECK( attribute.location == to_base( location ) );
            CHECK( attribute.format == type );
            CHECK( attribute.offset == offset );
        };
        checkAttribute( input.attributes[0], AttribLocation::POSITION, VK_FORMAT_R32G32_SFLOAT, offsetof( FONSvert, pos ) );
        checkAttribute( input.attributes[1], AttribLocation::TEXCOORD, VK_FORMAT_R32G32_SFLOAT, offsetof( FONSvert, tcoords ) );
        checkAttribute( input.attributes[2], AttribLocation::COLOR, VK_FORMAT_R8G8B8A8_UNORM, offsetof( FONSvert, colours ) );
    }

    TEST_CASE( "FontStash keeps the atlas only after successful creation", "[render_smoke][font]" )
    {
        struct AtlasState
        {
            I32 _createResult = 1;
            I32 _resizeResult = 1;
            I32 _gpuWidth = 0;
            I32 _gpuHeight = 0;
            U32 _creates = 0u;
            U32 _resizes = 0u;
            U32 _deletes = 0u;
        } state;

        FONSparams params{};
        params.width = 32;
        params.height = 32;
        params.userPtr = &state;
        params.renderCreate = []( void* userPtr, const int width, const int height )
        {
            AtlasState& atlas = *static_cast<AtlasState*>( userPtr );
            ++atlas._creates;
            if ( atlas._createResult != 0 )
            {
                atlas._gpuWidth = width;
                atlas._gpuHeight = height;
            }
            return atlas._createResult;
        };
        params.renderResize = []( void* userPtr, const int width, const int height )
        {
            AtlasState& atlas = *static_cast<AtlasState*>( userPtr );
            ++atlas._resizes;
            if ( atlas._resizeResult == 0 )
            {
                return 0;
            }
            atlas._gpuWidth = width;
            atlas._gpuHeight = height;
            return 1;
        };
        params.renderDelete = []( void* userPtr )
        {
            ++static_cast<AtlasState*>( userPtr )->_deletes;
        };

        SECTION( "A successfully created atlas remains usable until deletion" )
        {
            FONScontext* context = fonsCreateInternal( &params );
            REQUIRE( context != nullptr );
            CHECK( state._creates == 1u );
            CHECK( state._deletes == 0u );
            CHECK( fonsExpandAtlas( context, 64, 64 ) == 1 );
            CHECK( state._resizes == 1u );

            state._resizeResult = 0;
            CHECK( fonsExpandAtlas( context, 128, 128 ) == 0 );
            int width = 0;
            int height = 0;
            fonsGetAtlasSize( context, &width, &height );
            CHECK( width == 64 );
            CHECK( height == 64 );
            CHECK( state._gpuWidth == width );
            CHECK( state._gpuHeight == height );
            fonsDeleteInternal( context );
            CHECK( state._deletes == 1u );
        }

        SECTION( "A failed GPU resize leaves the CPU and GPU atlas sizes matching" )
        {
            FONScontext* context = fonsCreateInternal( &params );
            REQUIRE( context != nullptr );
            REQUIRE( fonsExpandAtlas( context, 64, 64 ) == 1 );
            CHECK( state._gpuWidth == 64 );
            CHECK( state._gpuHeight == 64 );

            const U32 resizesBeforeFailure = state._resizes;
            state._resizeResult = 0;
            CHECK( fonsExpandAtlas( context, 128, 128 ) == 0 );
            CHECK( state._resizes == resizesBeforeFailure + 1u );

            int width = 0;
            int height = 0;
            fonsGetAtlasSize( context, &width, &height );
            CHECK( width == 64 );
            CHECK( height == 64 );
            CHECK( state._gpuWidth == 64 );
            CHECK( state._gpuHeight == 64 );

            // A later dirty upload must keep using the matching size, not the failed target.
            state._resizeResult = 1;
            CHECK( fonsExpandAtlas( context, 128, 128 ) == 1 );
            fonsGetAtlasSize( context, &width, &height );
            CHECK( width == 128 );
            CHECK( height == 128 );
            CHECK( state._gpuWidth == width );
            CHECK( state._gpuHeight == height );
            fonsDeleteInternal( context );
        }

        SECTION( "A failed atlas creation returns no context and releases its resources" )
        {
            state._createResult = 0;
            CHECK( fonsCreateInternal( &params ) == nullptr );
            CHECK( state._creates == 1u );
            CHECK( state._deletes == 1u );
        }
    }

    TEST_CASE( "FontStash atlas grows in doubling steps up to its configured maximum", "[render_smoke][font]" )
    {
        static_assert( NextFontAtlasSize( Config::Font::ATLAS_INITIAL_SIZE ) == Config::Font::ATLAS_INITIAL_SIZE * 2 );
        static_assert( NextFontAtlasSize( Config::Font::ATLAS_MAX_SIZE ) == Config::Font::ATLAS_MAX_SIZE );

        I32 size = Config::Font::ATLAS_INITIAL_SIZE;
        for ( U8 steps = 0u; steps < 16u && NextFontAtlasSize( size ) != size; ++steps )
        {
            const I32 next = NextFontAtlasSize( size );
            CHECK( next > size );
            CHECK( next <= Config::Font::ATLAS_MAX_SIZE );
            size = next;
        }
        CHECK( size == Config::Font::ATLAS_MAX_SIZE );
        CHECK( NextFontAtlasSize( Config::Font::ATLAS_MAX_SIZE - 1 ) == Config::Font::ATLAS_MAX_SIZE );
    }

    TEST_CASE( "Font vertex ring hands out every slot once per frame and stays exhausted until reset", "[render_smoke][font]" )
    {
        constexpr U32 slotCount = 8u;
        FontVertexSlots slots;
        U32 slot = 0u;

        for ( U32 expected = 0u; expected < slotCount; ++expected )
        {
            REQUIRE( slots.take( slotCount, slot ) );
            CHECK( slot == expected );
        }

        // A wrapped ring must not start writing slots that this frame's earlier draws still read
        for ( U8 attempt = 0u; attempt < 2u * slotCount; ++attempt )
        {
            CHECK_FALSE( slots.take( slotCount, slot ) );
        }
        CHECK_FALSE( slots.take( slotCount * 2u, slot ) );

        slots.reset();
        REQUIRE( slots.take( slotCount, slot ) );
        CHECK( slot == 0u );
    }

    TEST_CASE( "Immediate draws retain independent uniforms until their frame is flushed", "[render_smoke][uniforms][editor]" )
    {
        UniformDataSnapshots snapshots{ 2u };
        UniformData defaults;
        GFX::CommandBuffer commands;
        constexpr U64 customBinding = _ID( "customImmediateValue" );
        constexpr U64 matrixBinding = _ID( "dvd_WorldMatrix" );
        constexpr U32 drawCount = 24u;
        std::array<mat4<F32>, drawCount> expectedMatrices;
        std::array<const UniformData*, drawCount> expectedAddresses{};

        for (U32 i = 0u; i < drawCount; ++i)
        {
            defaults.set( customBinding, PushConstantType::UINT, i );
            expectedMatrices[i] = MAT4_IDENTITY;
            expectedMatrices[i]._vec[3].x = to_F32(i + 1u);
            snapshots.record( 42u, defaults, [&](UniformData& uniforms)
            {
                uniforms.set( matrixBinding, PushConstantType::MAT4, expectedMatrices[i] );
                expectedAddresses[i] = &uniforms;
                GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( commands )->_uniformData = &uniforms;
            } );
        }

        REQUIRE( commands.commands().size() == drawCount );
        for (U32 i = 0u; i < drawCount; ++i)
        {
            const auto* command = commands.commands()[i]->As<GFX::SendPushConstantsCommand>();
            REQUIRE( command->_uniformData == expectedAddresses[i] );
            const auto& entries = command->_uniformData->entries();
            REQUIRE( entries.size() == 2u );
            REQUIRE( entries[0]._bindingHash == customBinding );
            REQUIRE( entries[1]._bindingHash == matrixBinding );
            U32 customValue = U32_MAX;
            std::memcpy( &customValue, command->_uniformData->data( entries[0]._range._startOffset ), sizeof(customValue) );
            CHECK( customValue == i );
            CHECK( std::memcmp( command->_uniformData->data( entries[1]._range._startOffset ),
                                &expectedMatrices[i], sizeof(expectedMatrices[i]) ) == 0 );
            for (U32 j = 0u; j < i; ++j)
            {
                CHECK( expectedAddresses[i] != expectedAddresses[j] );
            }
        }

        const Byte* firstStorage = expectedAddresses[0]->data( 0u );
        commands.clear();
        snapshots.record( 43u, defaults, [&](UniformData& uniforms)
        {
            CHECK( &uniforms == expectedAddresses[0] );
            uniforms.set( matrixBinding, PushConstantType::MAT4, expectedMatrices[0] );
            CHECK( uniforms.data( 0u ) == firstStorage );
        } );
    }

    TEST_CASE( "Immediate draws isolate concurrent view uniforms", "[render_smoke][uniforms][editor][threading]" )
    {
        UniformDataSnapshots snapshots{ 2u };
        const UniformData defaults;
        constexpr size_t viewCount = 8u;
        constexpr U64 viewBinding = _ID( "viewIndex" );
        std::array<UniformData*, viewCount> recorded{};
        std::array<std::thread, viewCount> workers;
        for (size_t i = 0u; i < viewCount; ++i)
        {
            workers[i] = std::thread( [&, i]
            {
                snapshots.record( 100u, defaults, [&](UniformData& uniforms)
                {
                    uniforms.set( viewBinding, PushConstantType::UINT, to_U32(i) );
                    recorded[i] = &uniforms;
                } );
            } );
        }
        for (std::thread& worker : workers)
        {
            worker.join();
        }

        for (size_t i = 0u; i < viewCount; ++i)
        {
            REQUIRE( recorded[i] != nullptr );
            REQUIRE( recorded[i]->entries().size() == 1u );
            const auto& entry = recorded[i]->entries().front();
            CHECK( entry._bindingHash == viewBinding );
            U32 view = U32_MAX;
            std::memcpy( &view, recorded[i]->data( entry._range._startOffset ), sizeof(view) );
            CHECK( view == i );
            for (size_t j = 0u; j < i; ++j)
            {
                CHECK( recorded[i] != recorded[j] );
            }
        }
    }

    namespace
    {
        constexpr U64 g_snapshotIdBinding = _ID( "snapshotId" );

        [[nodiscard]] U32 ReadSnapshotId( const UniformData& uniforms )
        {
            U32 id = U32_MAX;
            if ( !uniforms.entries().empty() && uniforms.entries().front()._bindingHash == g_snapshotIdBinding )
            {
                std::memcpy( &id, uniforms.data( uniforms.entries().front()._range._startOffset ), sizeof(id) );
            }
            return id;
        }
    }

    TEST_CASE( "Uniform snapshots keep their addresses across page and overflow growth", "[render_smoke][uniforms][threading]" )
    {
        UniformDataSnapshots snapshots{ 1u };
        const UniformData defaults;
        constexpr U32 count = to_U32( UniformDataSnapshots::LOCK_FREE_CAPACITY ) + 300u;
        vector<UniformData*> addresses;
        addresses.reserve( count );
        for ( U32 i = 0u; i < count; ++i )
        {
            snapshots.record( 5u, defaults, [&]( UniformData& uniforms )
            {
                uniforms.set( g_snapshotIdBinding, PushConstantType::UINT, i );
                addresses.push_back( &uniforms );
            } );
        }

        REQUIRE( addresses.size() == count );
        for ( U32 i = 0u; i < count; ++i )
        {
            CHECK( ReadSnapshotId( *addresses[i] ) == i );
            if ( i > 0u )
            {
                CHECK( addresses[i] != addresses[i - 1u] );
            }
        }

        for ( U32 i = 0u; i < count; ++i )
        {
            snapshots.record( 6u, defaults, [&]( UniformData& uniforms )
            {
                CHECK( &uniforms == addresses[i] );
            } );
        }
    }

    TEST_CASE( "Concurrent uniform snapshots claim unique slots and restart each frame", "[render_smoke][uniforms][threading]" )
    {
        UniformDataSnapshots snapshots{ 4u };
        const UniformData defaults;
        constexpr U32 workerCount = 8u;
        constexpr U32 perWorker = 400u;
        constexpr U32 total = workerCount * perWorker;

        const auto recordFrame = [&]( const U64 frame )
        {
            std::array<vector<UniformData*>, workerCount> recorded;
            std::array<std::thread, workerCount> workers;
            for ( U32 worker = 0u; worker < workerCount; ++worker )
            {
                workers[worker] = std::thread( [&, worker]
                {
                    for ( U32 i = 0u; i < perWorker; ++i )
                    {
                        const U32 id = worker * perWorker + i;
                        snapshots.record( frame, defaults, [&]( UniformData& uniforms )
                        {
                            uniforms.set( g_snapshotIdBinding, PushConstantType::UINT, id );
                            recorded[worker].push_back( &uniforms );
                        } );
                    }
                } );
            }
            for ( std::thread& worker : workers )
            {
                worker.join();
            }

            vector<UniformData*> addresses;
            addresses.reserve( total );
            for ( U32 worker = 0u; worker < workerCount; ++worker )
            {
                for ( U32 i = 0u; i < perWorker; ++i )
                {
                    CHECK( ReadSnapshotId( *recorded[worker][i] ) == worker * perWorker + i );
                    addresses.push_back( recorded[worker][i] );
                }
            }
            std::sort( addresses.begin(), addresses.end() );
            CHECK( std::adjacent_find( addresses.begin(), addresses.end() ) == addresses.end() );
            return addresses;
        };

        const vector<UniformData*> firstFrame = recordFrame( 20u );
        CHECK( firstFrame.size() == total );
        const vector<UniformData*> secondFrame = recordFrame( 21u );
        CHECK( secondFrame.size() == total );
        CHECK( std::equal( firstFrame.begin(), firstFrame.end(), secondFrame.begin(), secondFrame.end() ) );
    }

    TEST_CASE( "Uniform snapshot callbacks run without blocking other recorders", "[render_smoke][uniforms][threading]" )
    {
        UniformDataSnapshots snapshots{ 2u };
        const UniformData defaults;
        std::atomic_bool entered{false};
        std::atomic_bool release{false};
        std::atomic_bool recordedWhileBlocked{false};
        UniformData* blockedSlot = nullptr;
        UniformData* otherSlot = nullptr;
        UniformData* nestedSlot = nullptr;

        std::thread blocker( [&]
        {
            snapshots.record( 9u, defaults, [&]( UniformData& uniforms )
            {
                blockedSlot = &uniforms;
                snapshots.record( 9u, defaults, [&]( UniformData& nested ) { nestedSlot = &nested; } );
                entered.store( true, std::memory_order_release );
                while ( !release.load( std::memory_order_acquire ) )
                {
                    std::this_thread::yield();
                }
            } );
        } );
        while ( !entered.load( std::memory_order_acquire ) )
        {
            std::this_thread::yield();
        }

        std::thread other( [&]
        {
            snapshots.record( 9u, defaults, [&]( UniformData& uniforms ) { otherSlot = &uniforms; } );
            recordedWhileBlocked.store( true, std::memory_order_release );
        } );
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
        while ( !recordedWhileBlocked.load( std::memory_order_acquire ) && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::yield();
        }
        const bool finishedEarly = recordedWhileBlocked.load( std::memory_order_acquire );
        release.store( true, std::memory_order_release );
        blocker.join();
        other.join();

        CHECK( finishedEarly );
        REQUIRE( blockedSlot != nullptr );
        REQUIRE( otherSlot != nullptr );
        REQUIRE( nestedSlot != nullptr );
        CHECK( blockedSlot != otherSlot );
        CHECK( blockedSlot != nestedSlot );
        CHECK( otherSlot != nestedSlot );
    }

    TEST_CASE( "HiZ view uniforms retain their entity counts and frusta until translation", "[renderer][hiz][uniforms][render_smoke]" )
    {
        UniformDataSnapshots snapshots;
        const UniformData defaults;
        GFX::CommandBuffer commands;
        constexpr U64 countBinding = _ID( "dvd_numEntities" );
        constexpr U64 planesBinding = _ID( "dvd_frustumPlanes" );
        constexpr size_t viewCount = 8u;
        std::array<std::array<float4, 6u>, viewCount> planes{};
        for ( size_t view = 0u; view < viewCount; ++view )
        {
            planes[view].fill( float4{ to_F32( view ), 2.f, 3.f, 4.f } );
            snapshots.record( 17u, defaults, [&]( UniformData& uniforms )
            {
                uniforms.set( countBinding, PushConstantType::UINT, to_U32( view + 1u ) );
                uniforms.set( planesBinding, PushConstantType::VEC4, planes[view] );
                GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( commands )->_uniformData = &uniforms;
            } );
        }
        REQUIRE( commands.commands().size() == viewCount );
        for ( size_t view = 0u; view < viewCount; ++view )
        {
            const auto* command = commands.commands()[view]->As<GFX::SendPushConstantsCommand>();
            const auto& entries = command->_uniformData->entries();
            REQUIRE( entries.size() == 2u );
            REQUIRE( entries[0]._bindingHash == countBinding );
            REQUIRE( entries[1]._bindingHash == planesBinding );
            U32 count = 0u;
            std::memcpy( &count, command->_uniformData->data( entries[0]._range._startOffset ), sizeof(count) );
            CHECK( count == view + 1u );
            CHECK( std::memcmp( command->_uniformData->data( entries[1]._range._startOffset ),
                                planes[view].data(), sizeof(planes[view]) ) == 0 );
        }
        CHECK( defaults.entries().empty() );
    }

    TEST_CASE( "Additional render commands retain their package's uniform storage", "[render_smoke][uniforms]" )
    {
        RenderPackage package;
        RenderPackage otherPackage;
        GFX::CommandBuffer commands;
        constexpr U64 chunkBinding = _ID( "dvd_terrainChunkOffset" );

        {
            GFX::SendPushConstantsCommand cull = package.additionalPushConstantsCmd();
            REQUIRE( cull._uniformData != nullptr );
            CHECK( cull._uniformData == package.pushConstantsCmd()._uniformData );
            CHECK( cull._uniformData != otherPackage.additionalPushConstantsCmd()._uniformData );
            cull._uniformData->set( chunkBinding, PushConstantType::UINT, 7u );
            GFX::EnqueueCommand( commands, cull );
        }

        REQUIRE( commands.commands().size() == 1u );
        const auto* queued = commands.commands().front()->As<GFX::SendPushConstantsCommand>();
        REQUIRE( queued->_uniformData != nullptr );
        REQUIRE( queued->_uniformData->entries().size() == 1u );
        const UniformData::Entry& entry = queued->_uniformData->entries().front();
        CHECK( entry._bindingHash == chunkBinding );
        U32 chunkIndex = 0u;
        std::memcpy( &chunkIndex, queued->_uniformData->data( entry._range._startOffset ), sizeof( chunkIndex ) );
        CHECK( chunkIndex == 7u );

        Clear( package );
        CHECK( package.additionalPushConstantsCmd()._uniformData == package.pushConstantsCmd()._uniformData );
    }

    TEST_CASE( "Render package preparation is copied separately from draw commands", "[render_smoke][vegetation][commands]" )
    {
        GFX::InitPools( 4u );
        SCOPE_EXIT
        {
            GFX::DestroyPools();
        };

        RenderPackage package;
        GFX::CommandBuffer pass;
        AppendPreparationCommands( package, pass );
        CHECK( pass.commands().empty() );

        const Handle<GFX::CommandBuffer> prepHandle = GetPreparationCommandBuffer( package );
        REQUIRE( prepHandle == GetPreparationCommandBuffer( package ) );
        GFX::CommandBuffer* preparation = GFX::Get( prepHandle );
        REQUIRE( preparation != nullptr );
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( *preparation )->_workGroupSize.set( 1u, 1u, 1u );
        AppendPreparationCommands( package, pass );

        GFX::CommandBuffer* draw = GFX::Get( GetCommandBuffer( package ) );
        REQUIRE( draw != nullptr );
        GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( *draw );
        preparation->clear();

        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( pass );
        pass.add( *draw );
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( pass );
        REQUIRE( pass.commands().size() == 4u );
        CHECK( pass.commands()[0]->type() == GFX::CommandType::DISPATCH_SHADER_TASK );
        CHECK( pass.commands()[1]->type() == GFX::CommandType::BEGIN_RENDER_PASS );
        CHECK( pass.commands()[2]->type() == GFX::CommandType::BIND_SHADER_RESOURCES );
        CHECK( pass.commands()[3]->type() == GFX::CommandType::END_RENDER_PASS );

        Clear( package );
        GFX::CommandBuffer afterClear;
        AppendPreparationCommands( package, afterClear );
        CHECK( afterClear.commands().empty() );
    }

    TEST_CASE("Vegetation occlusion commands remain outside depth and colour passes", "[renderer][vegetation][commands]")
    {
        GFX::InitPools(4u);
        SCOPE_EXIT { GFX::DestroyPools(); };
        RenderPackage package;
        GFX::CommandBuffer view;
        AppendOcclusionCommands(package, view);
        CHECK(view.commands().empty());
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(*GFX::Get(GetPreparationCommandBuffer(package)))->_workGroupSize.x = 1u;
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(*GFX::Get(GetOcclusionCommandBuffer(package)))->_workGroupSize.x = 2u;
        AppendPreparationCommands(package, view);
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(view);
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(view);
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(view)->_workGroupSize.x = 3u; // Current-view Hi-Z.
        AppendOcclusionCommands(package, view);
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(view);
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(view);
        GFX::Get(GetOcclusionCommandBuffer(package))->clear();
        REQUIRE(view.commands().size() == 7u);
        CHECK(view.commands()[0]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 1u);
        CHECK(view.commands()[3]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 3u);
        CHECK(view.commands()[4]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 2u);
        Clear(package);
        GFX::CommandBuffer afterClear;
        AppendOcclusionCommands(package, afterClear);
        CHECK(afterClear.commands().empty());
    }

    namespace
    {
        void RecordIndependentCompute( RenderPackage& package, LockableBuffer& buffer,
                                       const BufferRange<> range, const U32 dispatch, const bool occlusion = false )
        {
            package.independentCompute( true );
            GFX::CommandBuffer& commands = *GFX::Get( occlusion ? GetOcclusionCommandBuffer( package )
                                                               : GetPreparationCommandBuffer( package ) );
            auto* before = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( commands );
            before->_bufferLocks.push_back( { range, BufferSyncUsage::GPU_READ_TO_GPU_WRITE, &buffer } );
            before->_bufferLocks.push_back( { range, BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE, &buffer } );
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( commands )->_workGroupSize.set( dispatch, 1u, 1u );
            auto* after = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( commands );
            after->_bufferLocks.push_back( { range, BufferSyncUsage::GPU_WRITE_TO_GPU_READ, &buffer } );
        }
    }

    TEST_CASE( "Independent compute batches retain every disjoint range and dispatch", "[render_smoke][vegetation][compute_batch]" )
    {
        GFX::InitPools( 4u );
        SCOPE_EXIT { GFX::DestroyPools(); };
        LockableBuffer grass;
        LockableBuffer trees;
        RenderPackage first;
        RenderPackage second;
        RenderPackage gap;
        RenderPackage otherBuffer;
        RenderPackage empty;
        RecordIndependentCompute( first, grass, { 0u, 16u }, 1u );
        RecordIndependentCompute( second, grass, { 24u, 8u }, 2u );
        RecordIndependentCompute( gap, grass, { 16u, 8u }, 3u );
        RecordIndependentCompute( otherBuffer, trees, { 0u, 16u }, 4u );
        const std::array packages{ &first, &empty, &second, &gap, &otherBuffer };
        BufferLocks scratch;
        GFX::CommandBuffer view;
        AppendPreparationCommands( packages, view, scratch );

        REQUIRE( view.commands().size() == 6u );
        REQUIRE( view.commands().front()->type() == GFX::CommandType::MEMORY_BARRIER );
        REQUIRE( view.commands().back()->type() == GFX::CommandType::MEMORY_BARRIER );
        for ( U32 i = 1u; i <= 4u; ++i )
        {
            REQUIRE( view.commands()[i]->type() == GFX::CommandType::DISPATCH_SHADER_TASK );
            CHECK( view.commands()[i]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == i );
        }
        const auto* before = view.commands().front()->As<GFX::MemoryBarrierCommand>();
        const auto* after = view.commands().back()->As<GFX::MemoryBarrierCommand>();
        REQUIRE( before->_bufferLocks.size() == 4u );
        REQUIRE( after->_bufferLocks.size() == 2u );
        for ( const BufferLock& lock : before->_bufferLocks )
        {
            CHECK( (lock._type == BufferSyncUsage::GPU_READ_TO_GPU_WRITE ||
                    lock._type == BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE) );
            CHECK( lock._range == (lock._buffer == &grass ? BufferRange<>{ 0u, 32u } : BufferRange<>{ 0u, 16u }) );
        }
        for ( const BufferLock& lock : after->_bufferLocks )
        {
            CHECK( lock._type == BufferSyncUsage::GPU_WRITE_TO_GPU_READ );
            CHECK( lock._range == (lock._buffer == &grass ? BufferRange<>{ 0u, 32u } : BufferRange<>{ 0u, 16u }) );
        }
        CHECK( scratch.empty() );
        GFX::Get( GetPreparationCommandBuffer( first ) )->clear();
        CHECK( view.commands().size() == 6u );

        Clear( first );
        CHECK_FALSE( first.independentCompute() );
    }

    TEST_CASE( "Completed view slots transfer commands in original GPU order", "[render_smoke][renderer][render_stage]" )
    {
        GFX::CommandBuffer destination;
        std::array<GFX::CommandBuffer, 5u> slots;
        const auto append = []( GFX::CommandBuffer& commands, const U32 value )
        {
            GFX::EnqueueCommand<GFX::SetViewportCommand>( commands )->_viewport = Rect<I32>{ to_I32( value ), 0, 100, 100 };
        };
        append( destination, 10u );
        append( destination, 20u );
        append( destination, 30u );
        append( slots[0], 1u );
        append( slots[1], 2u );
        append( slots[3], 3u );
        append( slots[4], 4u );
        const auto* transferred = slots[0].commands().front();
        constexpr std::array<size_t, 5u> positions{{ 0u, 1u, 1u, 1u, 3u }};
        for ( size_t i = slots.size(); i > 0u; --i )
        {
            destination.insert( MOV( slots[i - 1u] ), positions[i - 1u] );
            CHECK( slots[i - 1u].commands().empty() );
        }
        REQUIRE( destination.commands().size() == 7u );
        CHECK( destination.commands().front() == transferred );
        constexpr std::array<U32, 7u> expected{{ 1u, 10u, 2u, 3u, 20u, 30u, 4u }};
        destination.batch();
        REQUIRE( destination.commands().size() == expected.size() );
        for ( size_t i = 0u; i < expected.size(); ++i )
        {
            CHECK( destination.commands()[i]->As<GFX::SetViewportCommand>()->_viewport.x == to_I32( expected[i] ) );
        }
        append( slots[0], 5u );
        destination.insert( MOV( slots[0] ), destination.commands().size() );
        CHECK( destination.commands().back()->As<GFX::SetViewportCommand>()->_viewport.x == 5 );
    }

    TEST_CASE( "Command-buffer range copies participate in batching", "[render_smoke][vegetation][compute_batch]" )
    {
        LockableBuffer buffer;
        GFX::CommandBuffer source;
        for ( size_t i = 0u; i < 2u; ++i )
        {
            auto* barrier = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( source );
            barrier->_bufferLocks.push_back( { { i * 16u, 16u }, BufferSyncUsage::GPU_WRITE_TO_GPU_READ, &buffer } );
        }
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( source )->_workGroupSize.x = 1u;
        GFX::CommandBuffer copy;
        copy.add( source, 0u, 2u );
        source.clear();
        REQUIRE( copy.commands().size() == 2u );
        copy.batch();
        REQUIRE( copy.commands().size() == 1u );
        CHECK( copy.commands().front()->As<GFX::MemoryBarrierCommand>()->_bufferLocks.front()._range ==
               (BufferRange<>{ 0u, 32u }) );
    }

    TEST_CASE( "Command chunks preserve addresses across growth and cross-thread adoption", "[renderer][command_buffer]" )
    {
        GFX::CommandBuffer source;
        GFX::CommandBuffer destination;
        CHECK( source.commandStorageBytes() == 0u );
        constexpr size_t commandCount = 5000u;
        std::array<GFX::SetViewportCommand*, commandCount> addresses{};
        std::thread recorder( [&]
        {
            for ( size_t i = 0u; i < commandCount; ++i )
            {
                addresses[i] = source.add<GFX::SetViewportCommand>();
                addresses[i]->_viewport = Rect<I32>{ to_I32( i ), 0, 1, 1 };
            }
        } );
        recorder.join();
        REQUIRE( source.commandStorageBytes() > Config::CommandMemory::MIN_COMMAND_CHUNK_BYTES );
        const size_t bytes = source.commandStorageBytes();
        destination.insert( MOV( source ), 0u );
        CHECK( source.commandStorageBytes() == 0u );
        source.clear();
        CHECK( destination.commandStorageBytes() == bytes );
        for ( size_t i = 0u; i < commandCount; ++i )
        {
            CHECK( destination.commands()[i] == addresses[i] );
            CHECK( addresses[i]->_viewport.x == to_I32( i ) );
        }
        destination.clear();
        CHECK( destination.commandStorageBytes() == 0u );
        destination.add<GFX::SetViewportCommand>();
        destination.clear();
        source.add<GFX::SetViewportCommand>();
        source.clear();
    }

    TEST_CASE( "Command chunks reuse pooled storage after warmup", "[renderer][command_buffer]" )
    {
        GFX::CommandBuffer commands;
        const auto record = [&commands]
        {
            for ( size_t i = 0u; i < 5000u; ++i )
            {
                commands.add<GFX::SetViewportCommand>()->_viewport.x = to_I32( i );
            }
            commands.clear();
        };
        for ( size_t i = 0u; i < 3u; ++i )
        {
            record();
        }
        const size_t allocations = GFX::CommandMemory::GetStats()._heapAllocations;
        record();
        CHECK( GFX::CommandMemory::GetStats()._heapAllocations == allocations );
    }

    TEST_CASE( "Passes tracking separate bind failures retain their own pipeline binds",
               "[renderer][command_buffer]" )
    {
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        const Pipeline                  pipeline{ descriptor };
        std::array<std::atomic_bool, 2> failures{};
        GFX::CommandBuffer              commands;
        for ( auto& failure : failures )
        {
            commands.add<GFX::BeginRenderPassCommand>()->_descriptor._bindFailure          = &failure;
            commands.add<GFX::BindPipelineCommand>()->_pipeline                            = &pipeline;
            commands.add<GFX::DrawCommand>()->_drawCommands.emplace_back()._cmd.indexCount = 3u;
            commands.add<GFX::EndRenderPassCommand>();
        }
        commands.batch();
        REQUIRE( commands.commands().size() == 8u );
        CHECK( commands.commands()[5]->type() == GFX::CommandType::BIND_PIPELINE );
        CHECK( std::get<0>( commands.validate() ) == GFX::ErrorType::NONE );
    }

    TEST_CASE( "Compute dispatches retain independent pipeline failure reports",
               "[renderer][command_buffer]" )
    {
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        const Pipeline                  pipeline{ descriptor };
        std::array<std::atomic_bool, 2> failures{};
        GFX::CommandBuffer              commands;
        for ( auto& failure : failures )
        {
            auto* const bind   = commands.add<GFX::BindPipelineCommand>();
            bind->_pipeline    = &pipeline;
            bind->_bindFailure = &failure;
            commands.add<GFX::DispatchShaderTaskCommand>()->_workGroupSize.set( 1u,
                                                                                1u,
                                                                                1u );
        }
        commands.batch();
        REQUIRE( commands.commands().size() == 4u );
        REQUIRE( commands.commands()[2]->type() == GFX::CommandType::BIND_PIPELINE );
        CHECK( commands.commands()[2]->As<GFX::BindPipelineCommand>()->_bindFailure == &failures[1] );
    }

    TEST_CASE( "Consecutive pipeline cleanup clears the owned command pointer", "[renderer][command_buffer]" )
    {
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        const Pipeline first{ descriptor };
        descriptor._stateBlock._depthTestEnabled = !descriptor._stateBlock._depthTestEnabled;
        const Pipeline second{ descriptor };
        REQUIRE( first.stateHash() != second.stateHash() );
        GFX::CommandBuffer commands;
        commands.add<GFX::BeginRenderPassCommand>();
        commands.add<GFX::BindPipelineCommand>()->_pipeline = &first;
        commands.add<GFX::BindPipelineCommand>()->_pipeline = &second;
        commands.add<GFX::DrawCommand>()->_drawCommands.emplace_back()._cmd.indexCount = 3u;
        commands.add<GFX::EndRenderPassCommand>();
        commands.batch();
        REQUIRE( commands.commands().size() == 4u );
        CHECK( commands.commands()[1]->As<GFX::BindPipelineCommand>()->_pipeline == &second );
        CHECK( std::get<0>( commands.validate() ) == GFX::ErrorType::NONE );
        commands.clear();
        CHECK( commands.commands().empty() );
    }

    TEST_CASE( "Batching keeps viewport and scissor commands that the previous state does not cover", "[renderer][command_buffer]" )
    {
        const Rect<I32> area{ 10, 20, 30, 40 };
        const auto countOf = []( const GFX::CommandBuffer& buffer, const GFX::CommandType type )
        {
            return std::ranges::count_if( buffer.commands(), [type]( const GFX::CommandBase* cmd )
            {
                return cmd->type() == type;
            } );
        };

        // Batching validates the buffer, and a draw needs a pipeline
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        const Pipeline pipeline{ descriptor };
        GFX::CommandBuffer commands;
        const auto draw = [&pipeline, &commands]
        {
            commands.add<GFX::BindPipelineCommand>()->_pipeline = &pipeline;
            commands.add<GFX::DrawCommand>()->_drawCommands.emplace_back()._cmd.indexCount = 3u;
        };

        SECTION( "Each render pass resets them, so every pass keeps its own" )
        {
            for ( U8 pass = 0u; pass < 2u; ++pass )
            {
                commands.add<GFX::BeginRenderPassCommand>();
                commands.add<GFX::SetViewportCommand>()->_viewport = area;
                commands.add<GFX::SetScissorCommand>()->_rect = area;
                draw();
                commands.add<GFX::EndRenderPassCommand>();
            }
            commands.batch();
            CHECK( countOf( commands, GFX::CommandType::SET_VIEWPORT ) == 2 );
            CHECK( countOf( commands, GFX::CommandType::SET_SCISSOR ) == 2 );
        }
        SECTION( "A pushed viewport is not the one set before it" )
        {
            commands.add<GFX::BeginRenderPassCommand>();
            commands.add<GFX::SetViewportCommand>()->_viewport = area;
            commands.add<GFX::PushViewportCommand>()->_viewport = Rect<I32>{ 0, 0, 5, 5 };
            commands.add<GFX::SetViewportCommand>()->_viewport = area;
            draw();
            commands.add<GFX::PopViewportCommand>();
            commands.add<GFX::EndRenderPassCommand>();
            commands.batch();
            CHECK( countOf( commands, GFX::CommandType::SET_VIEWPORT ) == 2 );
        }
        SECTION( "Repeats within one pass are still dropped" )
        {
            commands.add<GFX::BeginRenderPassCommand>();
            commands.add<GFX::SetViewportCommand>()->_viewport = area;
            draw();
            commands.add<GFX::SetViewportCommand>()->_viewport = area;
            draw();
            commands.add<GFX::EndRenderPassCommand>();
            commands.batch();
            CHECK( countOf( commands, GFX::CommandType::SET_VIEWPORT ) == 1 );
        }
    }

    TEST_CASE( "Commands added after a clear or a batch are still batched", "[renderer][command_buffer]" )
    {
        const Rect<I32> area{ 10, 20, 30, 40 };
        GFX::CommandBuffer commands;
        commands.clear( "Pooled", 4u );

        commands.add<GFX::SetViewportCommand>()->_viewport = area;
        commands.add<GFX::SetViewportCommand>()->_viewport = area;
        commands.batch();
        CHECK( commands.commands().size() == 1u );

        commands.add<GFX::SetViewportCommand>()->_viewport = area;
        commands.batch();
        CHECK( commands.commands().size() == 1u );
    }

    namespace
    {
        template<size_t... Indices>
        void PopulateEveryCommandType( GFX::CommandBuffer& buffer, std::index_sequence<Indices...> )
        {
            ( buffer.add<GFX::MapToDataType<static_cast<GFX::CommandType>( Indices )>>(), ... );
        }
    }

    TEST_CASE( "Command chunks copy and destroy every command type", "[renderer][command_buffer]" )
    {
        GFX::CommandBuffer source;
        GFX::CommandBuffer copy;
        PopulateEveryCommandType( source, std::make_index_sequence<to_base( GFX::CommandType::COUNT )>{} );
        copy.add( source );
        REQUIRE( copy.commands().size() == to_base( GFX::CommandType::COUNT ) );
        source.clear();
        for ( size_t i = 0u; i < copy.commands().size(); ++i )
        {
            CHECK( to_base( copy.commands()[i]->type() ) == i );
        }
        copy.clear();
        CHECK( copy.commandStorageBytes() == 0u );
    }

    TEST_CASE( "Command memory recycles blocks returned by another thread", "[renderer][command_buffer]" )
    {
        GFX::CommandMemory::Trim();
        SCOPE_EXIT { GFX::CommandMemory::Trim(); };
        const auto initial = GFX::CommandMemory::GetStats();
        constexpr size_t requestBytes = 200u;
        void* block = GFX::CommandMemory::Acquire( requestBytes );
        CHECK( reinterpret_cast<uintptr_t>( block ) % Config::CommandMemory::ALIGNMENT == 0u );
        const auto acquired = GFX::CommandMemory::GetStats();
        CHECK( acquired._heapAllocations == initial._heapAllocations + 1u );
        CHECK( acquired._liveBytes > initial._liveBytes );
        std::thread producer( [block]
        {
            GFX::CommandMemory::Release( block, requestBytes );
        } );
        producer.join();

        const auto returned = GFX::CommandMemory::GetStats();
        CHECK( returned._retainedBytes > 0u );
        CHECK( returned._liveBytes == initial._liveBytes );
        void* recycled = GFX::CommandMemory::Acquire( requestBytes );
        CHECK( recycled == block );
        CHECK( GFX::CommandMemory::GetStats()._heapAllocations == acquired._heapAllocations );
        GFX::CommandMemory::Release( recycled, requestBytes );
        GFX::CommandMemory::EndFrame();
        CHECK( GFX::CommandMemory::GetStats()._retainedBytes > 0u );
        for ( size_t i = 0u; i < Config::CommandMemory::TRIM_WINDOW_FRAMES; ++i )
        {
            GFX::CommandMemory::EndFrame();
        }
        CHECK( GFX::CommandMemory::GetStats()._retainedBytes == 0u );
    }

    TEST_CASE( "Command memory retains returns from many simultaneous producers", "[renderer][command_buffer]" )
    {
        GFX::CommandMemory::Trim();
        SCOPE_EXIT { GFX::CommandMemory::Trim(); };
        constexpr size_t producerCount = 40u;
        constexpr size_t requestBytes = 200u;
        std::array<void*, producerCount> blocks;
        for ( void*& block : blocks )
        {
            block = GFX::CommandMemory::Acquire( requestBytes );
        }
        std::atomic_size_t returned{ 0u };
        std::atomic_bool stop{ false };
        vector<std::thread> producers;
        for ( void* block : blocks )
        {
            producers.emplace_back( [&, block]
            {
                GFX::CommandMemory::Release( block, requestBytes );
                returned.fetch_add( 1u );
                while ( !stop.load() )
                {
                    std::this_thread::yield();
                }
            } );
        }
        while ( returned.load() != producerCount )
        {
            std::this_thread::yield();
        }
        const size_t allocations = GFX::CommandMemory::GetStats()._heapAllocations;
        for ( void*& block : blocks )
        {
            block = GFX::CommandMemory::Acquire( requestBytes );
        }
        const size_t afterAcquire = GFX::CommandMemory::GetStats()._heapAllocations;
        stop.store( true );
        for ( auto& producer : producers )
        {
            producer.join();
        }
        for ( void* block : blocks )
        {
            GFX::CommandMemory::Release( block, requestBytes );
        }
        CHECK( afterAcquire == allocations );
    }

    TEST_CASE( "Command memory spreads expired block trimming across frames", "[renderer][command_buffer]" )
    {
        GFX::CommandMemory::Trim();
        SCOPE_EXIT { GFX::CommandMemory::Trim(); };
        constexpr size_t blockCount = Config::CommandMemory::MAX_TRIM_BLOCKS_PER_CLASS * 3u;
        constexpr size_t requestBytes = 200u;
        std::array<void*, blockCount> blocks;
        for ( void*& block : blocks )
        {
            block = GFX::CommandMemory::Acquire( requestBytes );
        }
        for ( void* block : blocks )
        {
            GFX::CommandMemory::Release( block, requestBytes );
        }
        GFX::CommandMemory::EndFrame();
        const size_t retained = GFX::CommandMemory::GetStats()._retainedBytes;
        for ( size_t i = 1u; i < Config::CommandMemory::TRIM_WINDOW_FRAMES; ++i )
        {
            GFX::CommandMemory::EndFrame();
        }
        CHECK( GFX::CommandMemory::GetStats()._retainedBytes == retained );
        GFX::CommandMemory::EndFrame();
        CHECK( GFX::CommandMemory::GetStats()._retainedBytes == retained * 2u / 3u );
        GFX::CommandMemory::EndFrame();
        GFX::CommandMemory::EndFrame();
        CHECK( GFX::CommandMemory::GetStats()._retainedBytes == 0u );
    }

    TEST_CASE( "Command memory reserves free capacity independently of live blocks", "[renderer][command_buffer]" )
    {
        GFX::CommandMemory::Trim();
        SCOPE_EXIT { GFX::CommandMemory::Trim(); };
        constexpr size_t requestBytes = 200u;
        void* first = GFX::CommandMemory::Acquire( requestBytes );
        void* second = GFX::CommandMemory::Acquire( requestBytes );
        GFX::CommandMemory::Release( first, requestBytes );
        GFX::CommandMemory::EndFrame();
        const size_t retained = GFX::CommandMemory::GetStats()._retainedBytes;
        for ( size_t i = 0u; i < Config::CommandMemory::TRIM_WINDOW_FRAMES; ++i )
        {
            GFX::CommandMemory::EndFrame();
        }
        CHECK( GFX::CommandMemory::GetStats()._retainedBytes == retained );
        GFX::CommandMemory::Release( second, requestBytes );
        CHECK( GFX::CommandMemory::GetStats()._retainedBytes == retained * 2u );
        const size_t allocations = GFX::CommandMemory::GetStats()._heapAllocations;
        first = GFX::CommandMemory::Acquire( requestBytes );
        second = GFX::CommandMemory::Acquire( requestBytes );
        CHECK( GFX::CommandMemory::GetStats()._heapAllocations == allocations );
        GFX::CommandMemory::Release( first, requestBytes );
        GFX::CommandMemory::Release( second, requestBytes );
    }

    TEST_CASE( "Command payload overflow storage is reused after clear", "[renderer][command_buffer]" )
    {
        GFX::CommandMemory::Trim();
        SCOPE_EXIT { GFX::CommandMemory::Trim(); };
        GFX::CommandBuffer commands;
        const auto record = [&commands]
        {
            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( commands )->_bufferLocks.reserve( 8u );
        };

        const size_t before = GFX::CommandMemory::GetStats()._heapAllocations;
        record();
        const size_t warmed = GFX::CommandMemory::GetStats()._heapAllocations;
        CHECK( warmed > before );
        commands.clear();
        record();
        CHECK( GFX::CommandMemory::GetStats()._heapAllocations == warmed );
    }

    TEST_CASE( "Command memory frees oversize blocks directly", "[renderer][command_buffer]" )
    {
        const auto initial = GFX::CommandMemory::GetStats();
        constexpr size_t requestBytes = ( size_t{ 1u } << Config::CommandMemory::MAX_CLASS_SHIFT ) + 1u;
        void* block = GFX::CommandMemory::Acquire( requestBytes );
        const auto acquired = GFX::CommandMemory::GetStats();
        CHECK( acquired._heapAllocations == initial._heapAllocations + 1u );
        CHECK( acquired._liveBytes >= initial._liveBytes + requestBytes );
        GFX::CommandMemory::Release( block, requestBytes );
        const auto released = GFX::CommandMemory::GetStats();
        CHECK( released._liveBytes == initial._liveBytes );
        CHECK( released._retainedBytes == initial._retainedBytes );
    }

    TEST_CASE( "Command buffer batching preserves overflow barrier payloads", "[renderer][command_buffer]" )
    {
        std::array<LockableBuffer, 8u> buffers;
        GFX::CommandBuffer commands;
        for ( size_t i = 0u; i < buffers.size(); i += 4u )
        {
            auto& locks = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( commands )->_bufferLocks;
            for ( size_t j = i; j < i + 4u; ++j )
            {
                locks.push_back( { { j * 16u, 16u }, BufferSyncUsage::GPU_WRITE_TO_GPU_READ, &buffers[j] } );
            }
        }

        commands.batch();

        REQUIRE( commands.commands().size() == 1u );
        const auto& locks = commands.commands().front()->As<GFX::MemoryBarrierCommand>()->_bufferLocks;
        REQUIRE( locks.size() == buffers.size() );
        for ( size_t i = 0u; i < buffers.size(); ++i )
        {
            CHECK( locks[i]._buffer == &buffers[i] );
            CHECK( locks[i]._range == ( BufferRange<>{ i * 16u, 16u } ) );
        }
    }

    TEST_CASE( "Command buffer batching preserves large draw payloads and nested scopes", "[renderer][command_buffer]" )
    {
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        const Pipeline pipeline{ descriptor };
        GFX::CommandBuffer commands;
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( commands )->_scopeName = "outer";
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( commands );
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( commands )->_pipeline = &pipeline;
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( commands )->_scopeName = "inner";

        constexpr U32 drawsPerBatch = 2500u;
        for ( const U32 parity : { 1u, 0u } )
        {
            auto& draws = GFX::EnqueueCommand<GFX::DrawCommand>( commands )->_drawCommands;
            draws.reserve( drawsPerBatch );
            for ( U32 i = 0u; i < drawsPerBatch; ++i )
            {
                GenericDrawCommand& draw = draws.emplace_back();
                draw._commandOffset = ( i * 2u + parity ) * 2u;
                draw._cmd.indexCount = 3u;
            }
        }
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( commands );
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( commands );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( commands );

        commands.batch();

        CHECK( std::get<0>( commands.validate() ) == GFX::ErrorType::NONE );
        REQUIRE( commands.commands().size() == 8u );
        REQUIRE( commands.commands()[4]->type() == GFX::CommandType::DRAW_COMMANDS );
        const auto& draws = commands.commands()[4]->As<GFX::DrawCommand>()->_drawCommands;
        REQUIRE( draws.size() == drawsPerBatch * 2u );
        for ( U32 i = 0u; i < draws.size(); ++i )
        {
            CHECK( draws[i]._commandOffset == i * 2u );
            CHECK( draws[i]._cmd.indexCount == 3u );
        }
        const string text = commands.toString();
        const size_t outer = text.find( "outer" );
        const size_t inner = text.find( "inner" );
        REQUIRE( inner != string::npos );
        CHECK( outer < inner );
    }

    TEST_CASE( "Command buffer batching joins the draws of neighbouring commands", "[renderer][command_buffer]" )
    {
        PipelineDescriptor descriptor{};
        descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        const Pipeline pipeline{ descriptor };
        const std::array<PoolHandle, 2u> buffers{ PoolHandle{ 1u, 1u }, PoolHandle{ 2u, 1u } };
        GFX::CommandBuffer commands;
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( commands );
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( commands )->_pipeline = &pipeline;

        const auto addDraw = [&commands, &buffers]( const U32 offset, const U32 firstIndex ) -> GenericDrawCommand&
        {
            GenericDrawCommand& draw = GFX::EnqueueCommand<GFX::DrawCommand>( commands )->_drawCommands.emplace_back();
            draw._sourceBuffers      = buffers.data();
            draw._sourceBuffersCount = to_U16( buffers.size() );
            draw._commandOffset      = offset;
            draw._cmd.indexCount     = 3u;
            draw._cmd.firstIndex     = firstIndex;
            return draw;
        };
        const auto finish = [&commands]() -> const GFX::CommandBuffer::CommandList&
        {
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( commands );
            commands.batch();
            CHECK( std::get<0>( commands.validate() ) == GFX::ErrorType::NONE );
            return commands.commands();
        };

        // Past the size where the sort stops keeping equal elements in order
        constexpr U32 drawCount = 64u;

        SECTION( "contiguous offsets submitted out of order become one draw" )
        {
            for ( U32 i = 0u; i < drawCount; ++i )
            {
                // 37 shares no factor with the draw count, so every offset appears once
                enableOption( addDraw( 100u + ( i * 37u ) % drawCount, 0u ), CmdRenderOptions::RENDER_INDIRECT );
            }

            const auto& list = finish();
            REQUIRE( list.size() == 4u );
            const auto& draws = list[2]->As<GFX::DrawCommand>()->_drawCommands;
            REQUIRE( draws.size() == 1u );
            CHECK( draws.front()._commandOffset == 100u );
            CHECK( draws.front()._drawCount == drawCount );
        }

        SECTION( "a gap in the offsets keeps the draws on each side apart" )
        {
            for ( const U32 offset : { 7u, 3u, 8u, 2u, 1u } )
            {
                enableOption( addDraw( offset, 0u ), CmdRenderOptions::RENDER_INDIRECT );
            }

            const auto& list = finish();
            REQUIRE( list.size() == 4u );
            const auto& draws = list[2]->As<GFX::DrawCommand>()->_drawCommands;
            REQUIRE( draws.size() == 2u );
            CHECK( draws[0]._commandOffset == 1u );
            CHECK( draws[0]._drawCount == 3u );
            CHECK( draws[1]._commandOffset == 7u );
            CHECK( draws[1]._drawCount == 2u );
        }

        SECTION( "draws do not join across another command" )
        {
            enableOption( addDraw( 2u, 0u ), CmdRenderOptions::RENDER_INDIRECT );
            enableOption( addDraw( 1u, 0u ), CmdRenderOptions::RENDER_INDIRECT );
            GFX::EnqueueCommand<GFX::SetScissorCommand>( commands )->_rect = { 0, 0, 16, 16 };
            enableOption( addDraw( 4u, 0u ), CmdRenderOptions::RENDER_INDIRECT );
            enableOption( addDraw( 3u, 0u ), CmdRenderOptions::RENDER_INDIRECT );

            const auto& list = finish();
            REQUIRE( list.size() == 6u );
            for ( const auto& [index, offset] : { std::pair{ 2u, 1u }, std::pair{ 4u, 3u } } )
            {
                REQUIRE( list[index]->type() == GFX::CommandType::DRAW_COMMANDS );
                const auto& draws = list[index]->As<GFX::DrawCommand>()->_drawCommands;
                REQUIRE( draws.size() == 1u );
                CHECK( draws.front()._commandOffset == offset );
                CHECK( draws.front()._drawCount == 2u );
            }
        }

        SECTION( "direct draws keep their submission order" )
        {
            for ( U32 i = 0u; i < drawCount; ++i )
            {
                addDraw( 0u, i );
            }

            const auto& list = finish();
            REQUIRE( list.size() == 4u );
            const auto& draws = list[2]->As<GFX::DrawCommand>()->_drawCommands;
            REQUIRE( draws.size() == drawCount );
            for ( U32 i = 0u; i < drawCount; ++i )
            {
                CHECK( draws[i]._cmd.firstIndex == i );
            }
        }
    }

    TEST_CASE( "Command buffer copies own readback callbacks independently", "[renderer][command_buffer]" )
    {
        auto payload = std::make_shared<U32>( 7u );
        const std::weak_ptr<U32> lifetime = payload;
        U32 readbackValue = 0u;
        GFX::CommandBuffer source;
        auto* readback = GFX::EnqueueCommand<GFX::ReadTextureCommand>( source );
        readback->_texture = { ._generation = 0u, ._index = 1u };
        readback->_callback = [payload = MOV( payload ), &readbackValue]( const ImageReadbackData& )
        {
            readbackValue = *payload;
        };
        source.batch();
        REQUIRE( lifetime.use_count() == 1 );

        GFX::CommandBuffer copy;
        copy.add( source );
        REQUIRE( copy.commands().size() == 1u );
        CHECK( source.commands().front() != copy.commands().front() );
        CHECK( lifetime.use_count() == 2 );
        copy.batch();
        source.clear();
        REQUIRE( lifetime.use_count() == 1 );

        copy.commands().front()->As<GFX::ReadTextureCommand>()->_callback( ImageReadbackData{} );
        CHECK( readbackValue == 7u );
        copy.clear();
        CHECK( lifetime.expired() );
    }

    TEST_CASE( "Overlapping and ordinary compute packages retain their ordering", "[render_smoke][vegetation][compute_batch]" )
    {
        GFX::InitPools( 4u );
        SCOPE_EXIT { GFX::DestroyPools(); };
        LockableBuffer buffer;
        RenderPackage first;
        RenderPackage second;
        RenderPackage third;
        RecordIndependentCompute( first, buffer, { 0u, 16u }, 1u );
        RecordIndependentCompute( second, buffer, { 8u, 16u }, 2u );
        RecordIndependentCompute( third, buffer, { 24u, 8u }, 3u );
        BufferLocks scratch;
        GFX::CommandBuffer view;

        SECTION( "overlap separates batches but adjacent later ranges can share barriers" )
        {
            const std::array packages{ &first, &second, &third };
            AppendPreparationCommands( packages, view, scratch );
            REQUIRE( view.commands().size() == 7u );
            CHECK( view.commands()[0]->type() == GFX::CommandType::MEMORY_BARRIER );
            CHECK( view.commands()[1]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 1u );
            CHECK( view.commands()[2]->type() == GFX::CommandType::MEMORY_BARRIER );
            CHECK( view.commands()[3]->type() == GFX::CommandType::MEMORY_BARRIER );
            CHECK( view.commands()[4]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 2u );
            CHECK( view.commands()[5]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 3u );
            CHECK( view.commands()[6]->type() == GFX::CommandType::MEMORY_BARRIER );
            CHECK( view.commands()[6]->As<GFX::MemoryBarrierCommand>()->_bufferLocks.front()._range == (BufferRange<>{ 8u, 24u }) );
        }

        SECTION( "a non-independent command is not crossed" )
        {
            second.independentCompute( false );
            const std::array packages{ &first, &second, &third };
            AppendPreparationCommands( packages, view, scratch );
            REQUIRE( view.commands().size() == 9u );
            for ( size_t i = 0u; i < 3u; ++i )
            {
                CHECK( view.commands()[i * 3u]->type() == GFX::CommandType::MEMORY_BARRIER );
                CHECK( view.commands()[i * 3u + 1u]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == i + 1u );
                CHECK( view.commands()[i * 3u + 2u]->type() == GFX::CommandType::MEMORY_BARRIER );
            }
        }
    }

    TEST_CASE( "Independent occlusion stays after the current view's Hi-Z", "[render_smoke][vegetation][compute_batch]" )
    {
        GFX::InitPools( 4u );
        SCOPE_EXIT { GFX::DestroyPools(); };
        LockableBuffer buffer;
        RenderPackage first;
        RenderPackage second;
        RecordIndependentCompute( first, buffer, { 0u, 16u }, 1u );
        RecordIndependentCompute( second, buffer, { 16u, 16u }, 2u );
        RecordIndependentCompute( first, buffer, { 0u, 16u }, 3u, true );
        RecordIndependentCompute( second, buffer, { 16u, 16u }, 4u, true );
        const std::array packages{ &first, &second };
        BufferLocks scratch;
        GFX::CommandBuffer view;
        AppendPreparationCommands( packages, view, scratch );
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( view );
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( view );
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( view )->_workGroupSize.x = 5u;
        AppendOcclusionCommands( packages, view, scratch );
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( view );
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( view );

        REQUIRE( view.commands().size() == 13u );
        CHECK( view.commands()[1]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 1u );
        CHECK( view.commands()[2]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 2u );
        CHECK( view.commands()[4]->type() == GFX::CommandType::BEGIN_RENDER_PASS );
        CHECK( view.commands()[5]->type() == GFX::CommandType::END_RENDER_PASS );
        CHECK( view.commands()[6]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 5u );
        CHECK( view.commands()[7]->type() == GFX::CommandType::MEMORY_BARRIER );
        CHECK( view.commands()[8]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 3u );
        CHECK( view.commands()[9]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 4u );
        CHECK( view.commands()[10]->type() == GFX::CommandType::MEMORY_BARRIER );
        CHECK( view.commands()[11]->type() == GFX::CommandType::BEGIN_RENDER_PASS );
        CHECK( view.commands()[12]->type() == GFX::CommandType::END_RENDER_PASS );
    }

    TEST_CASE( "Unbatchable compute barriers preserve their original commands", "[renderer][vegetation][compute_batch]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        GFX::InitPools( 4u );
        SCOPE_EXIT { GFX::DestroyPools(); };
        LockableBuffer buffer;
        RenderPackage invalid;
        RenderPackage valid;
        RecordIndependentCompute( invalid, buffer, { 0u, 16u }, 1u );
        RecordIndependentCompute( valid, buffer, { 32u, 16u }, 2u );
        auto* source = GFX::Get( GetPreparationCommandBuffer( invalid ) );
        auto* before = source->commands().front()->As<GFX::MemoryBarrierCommand>();
        auto* after = source->commands().back()->As<GFX::MemoryBarrierCommand>();
        SECTION( "a whole-buffer sentinel is not widened" )
        {
            for ( BufferLock& lock : before->_bufferLocks )
            {
                lock._range = { 0u, U32_MAX };
            }
            after->_bufferLocks.front()._range = { 0u, U32_MAX };
        }
        SECTION( "an overflowing range is not merged" )
        {
            for ( BufferLock& lock : before->_bufferLocks )
            {
                lock._range = { SIZE_MAX - 4u, 8u };
            }
            after->_bufferLocks.front()._range = { SIZE_MAX - 4u, 8u };
        }
        SECTION( "unmatched post-compute ranges are not reordered" )
        {
            after->_bufferLocks.front()._range = { 0u, 8u };
        }
        const std::array packages{ &invalid, &valid };
        BufferLocks scratch;
        GFX::CommandBuffer view;
        AppendPreparationCommands( packages, view, scratch );
        REQUIRE( view.commands().size() == 6u );
        CHECK( view.commands()[0]->As<GFX::MemoryBarrierCommand>()->_bufferLocks.front()._range ==
               before->_bufferLocks.front()._range );
        CHECK( view.commands()[1]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 1u );
        CHECK( view.commands()[2]->As<GFX::MemoryBarrierCommand>()->_bufferLocks.front()._range ==
               after->_bufferLocks.front()._range );
        CHECK( view.commands()[4]->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize.x == 2u );
    }

    TEST_CASE("Hi-Z four-tap footprints cover rectangular and odd-sized pyramids", "[renderer][vegetation][hiz]")
    {
        using std::ceil;
        using std::floor;
        using std::log2;
        using std::min;
        using std::max;
        for (const U32 size : {1u, 3u, 5u, 719u, 1279u, 1920u})
        {
            for (const F32 width : {0.f, 0.00001f, 0.001f, 0.1f, 0.5f, 1.f})
            {
                const U32 mip = to_U32(HIZ_MIP_LEVEL(width * to_F32(size)));
                const F32 dimension = to_F32(max(size >> mip, 1u));
                for (const F32 start : {0.f, 0.2f, 0.51f, 0.99f})
                {
                    const F32 end = min(start + width, 1.f);
                    const F32 first = HIZ_TEXEL(start, dimension);
                    const F32 last = HIZ_TEXEL(end, dimension);
                    CHECK(first >= 0.f);
                    CHECK(last < dimension);
                    CHECK(HIZ_FOUR_TAP_COVERS(first, last));
                }
            }
        }
        CHECK_FALSE(HIZ_FOUR_TAP_COVERS(0, 2));
    }

    TEST_CASE( "Visible tree consumers schedule their preparation owner once", "[render_smoke][vegetation][commands]" )
    {
        struct Owner {};
        struct Package {};
        Owner grassAndTrees;
        Owner treesOnly;
        Package preparedGrass;
        vector<std::pair<Owner*, Package*>> owners{
            { &treesOnly, nullptr },
            { &grassAndTrees, nullptr },
            { &treesOnly, nullptr },
            { &grassAndTrees, &preparedGrass },
            { &grassAndTrees, nullptr }
        };
        vector<std::pair<Owner*, Package*>> selected;

        RenderPassExecutor::VisitPreparationOwners( owners, [&]( Owner& owner, Package* prepared )
        {
            selected.emplace_back( &owner, prepared );
        } );

        REQUIRE( selected.size() == 2u );
        CHECK( std::ranges::count_if( selected, [&]( const auto& entry )
        {
            return entry.first == &grassAndTrees && entry.second == &preparedGrass;
        } ) == 1 );
        CHECK( std::ranges::count_if( selected, [&]( const auto& entry )
        {
            return entry.first == &treesOnly && entry.second == nullptr;
        } ) == 1 );
    }

    TEST_CASE( "Vulkan attachment selections address cubemap faces and array layers", "[render_smoke][render_target]" )
    {
        SubRange range{};
        for ( U16 cube = 0u; cube < 7u; ++cube )
        {
            for ( U8 face = 0u; face < 6u; ++face )
            {
                const DrawLayerEntry entry{ ._layer = { cube, 1u }, ._cubeFace = face };
                REQUIRE( vkRenderTarget::GetAttachmentLayerRange( entry, 7u, true, range ) );
                CHECK( range._offset == cube * 6u + face );
                CHECK( range._count == 1u );
            }
        }

        CHECK( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 0u, ALL_LAYERS } }, 7u, true, range ) );
        CHECK( (range == SubRange{ 0u, 42u }) );
        CHECK( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 2u, ALL_LAYERS } }, 7u, true, range ) );
        CHECK( (range == SubRange{ 12u, 30u }) );
        CHECK( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 2u, 3u } }, 7u, true, range ) );
        CHECK( (range == SubRange{ 12u, 18u }) );
        CHECK( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 2u, ALL_LAYERS } }, 7u, false, range ) );
        CHECK( (range == SubRange{ 2u, 5u }) );
        CHECK( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 6u, 1u } }, 7u, false, range ) );
        CHECK( (range == SubRange{ 6u, 1u }) );

        CHECK_FALSE( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 7u, 1u } }, 7u, true, range ) );
        CHECK_FALSE( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 6u, 2u } }, 7u, true, range ) );
        CHECK_FALSE( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 0u, 0u } }, 7u, true, range ) );
        CHECK_FALSE( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 0u, 1u }, ._cubeFace = 6u }, 7u, true, range ) );
        CHECK_FALSE( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 0u, 2u }, ._cubeFace = 1u }, 7u, true, range ) );
        CHECK_FALSE( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 0u, ALL_LAYERS }, ._cubeFace = 1u }, 7u, true, range ) );
        CHECK_FALSE( vkRenderTarget::GetAttachmentLayerRange( { ._layer = { 0u, 1u }, ._cubeFace = 1u }, 7u, false, range ) );
    }

    TEST_CASE( "Render package uniforms remain stable when their owning collection grows", "[render_smoke][uniforms]" )
    {
        STATIC_REQUIRE_FALSE( std::is_copy_constructible_v<RenderPackage> );
        STATIC_REQUIRE_FALSE( std::is_move_constructible_v<RenderPackage> );

        vector<std::unique_ptr<RenderPackage>> packages;
        packages.emplace_back( std::make_unique<RenderPackage>() );
        RenderPackage& package = *packages.front();
        GFX::CommandBuffer commands;
        GFX::SendPushConstantsCommand constants = package.additionalPushConstantsCmd();
        constexpr U64 binding = _ID( "dvd_terrainChunkOffset" );
        constants._uniformData->set( binding, PushConstantType::UINT, 7u );
        GFX::EnqueueCommand( commands, constants );

        for ( U32 i = 0u; i < 128u; ++i )
        {
            packages.emplace_back( std::make_unique<RenderPackage>() );
        }

        REQUIRE( commands.commands().size() == 1u );
        const auto* queued = commands.commands().front()->As<GFX::SendPushConstantsCommand>();
        REQUIRE( queued->_uniformData == packages.front()->pushConstantsCmd()._uniformData );
        REQUIRE( queued->_uniformData->entries().size() == 1u );
        CHECK( queued->_uniformData->entries().front()._bindingHash == binding );
    }

    TEST_CASE( "Instanced pass packages keep their node indirection index during initialization", "[renderer][indirection][uniforms]" )
    {
        constexpr U32 nodeIndex = 37u;
        std::array<RenderPackage, 3u> packages;
        for ( RenderPackage& package : packages )
        {
            SetNodeIndirectionIndex( package, true, nodeIndex );
            const GFX::SendPushConstantsCommand recorded = package.pushConstantsCmd();

            SetNodeIndirectionIndex( package, true, nodeIndex );
            REQUIRE( recorded._uniformData != nullptr );
            REQUIRE( recorded._uniformData->entries().size() == 1u );
            const UniformData::Entry& entry = recorded._uniformData->entries().front();
            CHECK( entry._bindingHash == _ID( "INDIRECT_DATA_IDX" ) );
            CHECK( entry._type == PushConstantType::UINT );
            REQUIRE( entry._range._length == sizeof( U32 ) );
            U32 stored = U32_MAX;
            std::memcpy( &stored, recorded._uniformData->data( entry._range._startOffset ), sizeof( stored ) );
            CHECK( stored == nodeIndex );

            Clear( package );
            CHECK( package.pushConstantsCmd()._fastData.dataFlags() == PushConstantsStruct::DataFlags::NONE );
            SetNodeIndirectionIndex( package, true, 0u );
            std::memcpy( &stored, package.pushConstantsCmd()._uniformData->data( entry._range._startOffset ), sizeof( stored ) );
            CHECK( stored == 0u );
        }

        RenderPackage ordinary;
        SetNodeIndirectionIndex( ordinary, false, NodeIndirectionData::INVALID_IDX );
        CHECK( ordinary.pushConstantsCmd()._uniformData->entries().empty() );
        CHECK( ordinary.pushConstantsCmd()._fastData.dataFlags() == PushConstantsStruct::DataFlags::NONE );
    }

    TEST_CASE( "Render packages keep their node index after their recorded draws are merged", "[renderer][indirection][uniforms]" )
    {
        constexpr U64 INDEX_BINDING = _ID( "INDIRECT_DATA_IDX" );
        const auto storedIndex = []( const RenderPackage& package )
        {
            for ( const UniformData::Entry& entry : package.pushConstantsCmd()._uniformData->entries() )
            {
                if ( entry._bindingHash == INDEX_BINDING && entry._type != PushConstantType::COUNT )
                {
                    U32 stored = U32_MAX;
                    std::memcpy( &stored, package.pushConstantsCmd()._uniformData->data( entry._range._startOffset ), sizeof( stored ) );
                    return stored;
                }
            }
            return U32_MAX;
        };

        UniformDataSnapshots snapshots{ 2u };
        std::array<RenderPackage, 2u> packages;
        std::array<GFX::SendPushConstantsCommand, 2u> recorded{};
        for ( U32 frame = 1u; frame <= 3u; ++frame )
        {
            CAPTURE( frame );
            for ( U32 i = 0u; i < 2u; ++i )
            {
                // The second node moves to another slot in the last frame
                const U32 nodeIndex = i == 0u ? 37u : frame < 3u ? 41u : 5u;
                SetNodeIndirectionIndex( packages[i], true, nodeIndex );
                CHECK( packages[i].nodeIndirectionIndex() == nodeIndex );
                CHECK( storedIndex( packages[i] ) == nodeIndex );

                recorded[i] = RecordPushConstants( packages[i], snapshots, frame );
            }

            // Merging empties the uniforms of the second command
            REQUIRE( GFX::Merge( &recorded[0], &recorded[1] ) );
            CHECK( recorded[1]._uniformData->entries().empty() );
            CHECK( packages[1].pushConstantsCmd()._uniformData->contains( INDEX_BINDING ) );
        }

        // A node that starts to carry its index in the instance data drops the uniform, and gets it back afterwards
        SetNodeIndirectionIndex( packages[0], false, 37u );
        CHECK_FALSE( packages[0].pushConstantsCmd()._uniformData->contains( INDEX_BINDING ) );
        CHECK( packages[0].nodeIndirectionIndex() == NodeIndirectionData::INVALID_IDX );
        SetNodeIndirectionIndex( packages[0], true, 37u );
        CHECK( storedIndex( packages[0] ) == 37u );

        // Clearing a package keeps its uniforms, so the index stays known
        Clear( packages[0] );
        SetNodeIndirectionIndex( packages[0], true, 37u );
        CHECK( storedIndex( packages[0] ) == 37u );
    }

    TEST_CASE( "Buffer metrics support concurrent allocation accounting and snapshots", "[renderer][threading][metrics]" )
    {
        PerformanceMetrics metrics;
        metrics._gpuTimeInMS = 1.5f;
        metrics._syncObjectsInFlight[1] = 9u;
        constexpr size_t threadCount = 8u;
        constexpr size_t iterations = 4096u;
        std::array<std::thread, threadCount> workers;
        for ( size_t worker = 0u; worker < threadCount; ++worker )
        {
            workers[worker] = std::thread( [&, worker]
            {
                for ( size_t i = 0u; i < iterations; ++i )
                {
                    metrics._bufferVRAMUsage += 3u;
                    metrics._gpuBufferCount = worker + 1u;
                }
            } );
        }
        for ( std::thread& worker : workers )
        {
            worker.join();
        }

        CHECK( metrics._bufferVRAMUsage.load() == threadCount * iterations * 3u );
        CHECK( metrics._gpuBufferCount.load() >= 1u );
        CHECK( metrics._gpuBufferCount.load() <= threadCount );

        const PerformanceMetrics snapshot = metrics;
        metrics._bufferVRAMUsage -= 3u;
        metrics._gpuBufferCount = 0u;
        CHECK( snapshot._bufferVRAMUsage.load() == threadCount * iterations * 3u );
        CHECK( snapshot._gpuBufferCount.load() >= 1u );
        CHECK( snapshot._gpuTimeInMS == 1.5f );
        CHECK( snapshot._syncObjectsInFlight[1] == 9u );

        PerformanceMetrics assigned;
        assigned = snapshot;
        CHECK( assigned._bufferVRAMUsage.load() == snapshot._bufferVRAMUsage.load() );
        CHECK( assigned._gpuBufferCount.load() == snapshot._gpuBufferCount.load() );
        CHECK( assigned._gpuTimeInMS == snapshot._gpuTimeInMS );
        CHECK( assigned._syncObjectsInFlight[1] == snapshot._syncObjectsInFlight[1] );
    }

    TEST_CASE( "File texture arrays validate loaded layers against the descriptor", "[render_smoke][texture]" )
    {
        TextureDescriptor descriptor{};
        descriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        descriptor._layerCount = 8u;
        CHECK( Texture::HasValidFileLayerCount( descriptor, 8u ) );
        CHECK_FALSE( Texture::HasValidFileLayerCount( descriptor, 7u ) );
        CHECK_FALSE( Texture::HasValidFileLayerCount( descriptor, 1u ) );

        descriptor._texType = TextureType::TEXTURE_1D_ARRAY;
        descriptor._layerCount = 2u;
        CHECK( Texture::HasValidFileLayerCount( descriptor, 2u ) );
        CHECK_FALSE( Texture::HasValidFileLayerCount( descriptor, 1u ) );

        descriptor._texType = TextureType::TEXTURE_CUBE_ARRAY;
        CHECK( Texture::HasValidFileLayerCount( descriptor, 6u ) );
        CHECK( Texture::HasValidFileLayerCount( descriptor, 12u ) );
        CHECK_FALSE( Texture::HasValidFileLayerCount( descriptor, 0u ) );
        CHECK_FALSE( Texture::HasValidFileLayerCount( descriptor, 7u ) );
        CHECK( Texture::TextureLayersForImageLayers( descriptor._texType, 6u ) == 1u );
        CHECK( Texture::TextureLayersForImageLayers( descriptor._texType, 12u ) == 2u );

        descriptor._texType = TextureType::TEXTURE_2D;
        CHECK( Texture::HasValidFileLayerCount( descriptor, 1u ) );
        CHECK_FALSE( Texture::HasValidFileLayerCount( descriptor, 2u ) );
        CHECK( Texture::TextureLayersForImageLayers( TextureType::TEXTURE_2D_ARRAY, 8u ) == 8u );
    }

    TEST_CASE( "Texture views preserve cube and array layer ranges", "[render_smoke][texture]" )
    {
        SubRange range{};
        CHECK( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_CUBE_ARRAY, 7u,
                                          { 0u, ALL_LAYERS }, range ) );
        CHECK( (range == SubRange{ 0u, 7u }) );
        CHECK( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_CUBE_ARRAY, 7u,
                                          { 2u, ALL_LAYERS }, range ) );
        CHECK( (range == SubRange{ 2u, 5u }) );
        CHECK( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_CUBE_MAP, 7u,
                                          { 6u, 1u }, range ) );
        CHECK( (range == SubRange{ 6u, 1u }) );
        CHECK( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_2D_ARRAY, 7u,
                                          { 0u, ALL_LAYERS }, range ) );
        CHECK( (range == SubRange{ 0u, 42u }) );
        CHECK( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_2D, 7u,
                                          { 37u, 1u }, range ) );
        CHECK( (range == SubRange{ 37u, 1u }) );
        CHECK( Texture::GetViewLayerRange( TextureType::TEXTURE_2D_ARRAY, TextureType::TEXTURE_2D_ARRAY, 8u,
                                          { 3u, ALL_LAYERS }, range ) );
        CHECK( (range == SubRange{ 3u, 5u }) );
        CHECK( Texture::GetViewLayerRange( TextureType::TEXTURE_3D, TextureType::TEXTURE_3D, 1u,
                                          { 0u, ALL_LAYERS }, range ) );
        CHECK( (range == SubRange{ 0u, 1u }) );
        CHECK_FALSE( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_CUBE_ARRAY, 7u,
                                                { 7u, 1u }, range ) );
        CHECK_FALSE( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_2D_ARRAY, 7u,
                                                { 41u, 2u }, range ) );
        CHECK_FALSE( Texture::GetViewLayerRange( TextureType::TEXTURE_CUBE_ARRAY, TextureType::TEXTURE_2D, 7u,
                                                { 0u, 2u }, range ) );
        CHECK_FALSE( Texture::GetViewLayerRange( TextureType::TEXTURE_2D_ARRAY, TextureType::TEXTURE_2D_ARRAY, 8u,
                                                { 0u, 0u }, range ) );
    }

    TEST_CASE( "Only a request for every layer covers a whole texture", "[renderer][texture]" )
    {
        CHECK( Texture::CoversAllLayers( 8u, { 0u, ALL_LAYERS } ) );
        CHECK( Texture::CoversAllLayers( 8u, { 0u, 8u } ) );
        CHECK( Texture::CoversAllLayers( 1u, { 0u, 1u } ) );
        // The first layer alone must leave the rest of the array untouched.
        CHECK_FALSE( Texture::CoversAllLayers( 8u, { 0u, 1u } ) );
        CHECK_FALSE( Texture::CoversAllLayers( 8u, { 0u, 7u } ) );
        CHECK_FALSE( Texture::CoversAllLayers( 8u, { 3u, 1u } ) );
        CHECK_FALSE( Texture::CoversAllLayers( 8u, { 1u, ALL_LAYERS } ) );
    }

    TEST_CASE( "RenderTarget attachment descriptors stay clean across resize and MSAA transitions", "[render_smoke][render_target]" )
    {
        TextureDescriptor baseTex{};
        baseTex._mipMappingState = MipMappingState::AUTO;
        AddImageUsageFlag( baseTex, ImageUsage::SHADER_READ );

        const InternalRTAttachmentDescriptor colourAtt{ baseTex, SamplerDescriptor{}, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0, true };
        const InternalRTAttachmentDescriptor depthAtt{ baseTex, SamplerDescriptor{}, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0, true };

        // MSAA render textures strip SHADER_READ and RT_RESOLVE_TARGET and disable mipmapping;
        // Vulkan initial usage must land on the attachment layout (never RT_RESOLVE_TARGET).
        const TextureDescriptor msaaColourRender = RenderTarget::BuildRenderTextureDescriptor( colourAtt, 4u );
        CHECK( msaaColourRender._msaaSamples == 4u );
        CHECK( msaaColourRender._mipMappingState == MipMappingState::OFF );
        CHECK_FALSE( HasUsageFlagSet( msaaColourRender, ImageUsage::SHADER_READ ) );
        CHECK_FALSE( HasUsageFlagSet( msaaColourRender, ImageUsage::RT_RESOLVE_TARGET ) );
        CHECK( HasUsageFlagSet( msaaColourRender, ImageUsage::RT_COLOUR_ATTACHMENT ) );
        CHECK( vkTexture::InitialUsage( msaaColourRender ) == ImageUsage::RT_COLOUR_ATTACHMENT );

        const TextureDescriptor msaaDepthRender = RenderTarget::BuildRenderTextureDescriptor( depthAtt, 4u );
        CHECK( vkTexture::InitialUsage( msaaDepthRender ) == ImageUsage::RT_DEPTH_ATTACHMENT );

        // Resolve textures carry SHADER_READ + RT_RESOLVE_TARGET at 0 MSAA samples while preserving mipMappingState.
        const TextureDescriptor msaaColourResolve = RenderTarget::BuildResolveTextureDescriptor( colourAtt );
        CHECK( msaaColourResolve._msaaSamples == 0u );
        CHECK( msaaColourResolve._mipMappingState == MipMappingState::AUTO );
        CHECK( HasUsageFlagSet( msaaColourResolve, ImageUsage::SHADER_READ ) );
        CHECK( HasUsageFlagSet( msaaColourResolve, ImageUsage::RT_RESOLVE_TARGET ) );
        CHECK( vkTexture::InitialUsage( msaaColourResolve ) == ImageUsage::SHADER_READ );

        // Calling repeatedly (as resize() / updateSampleCount() do) preserves the source descriptor
        // and even strips RT_RESOLVE_TARGET if it was already set on the input.
        TextureDescriptor polluted = msaaColourResolve;
        const InternalRTAttachmentDescriptor pollutedAtt{ polluted, SamplerDescriptor{}, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0, true };
        const TextureDescriptor rebuiltMsaaRender = RenderTarget::BuildRenderTextureDescriptor( pollutedAtt, 4u );
        CHECK_FALSE( HasUsageFlagSet( rebuiltMsaaRender, ImageUsage::RT_RESOLVE_TARGET ) );
        CHECK( vkTexture::InitialUsage( rebuiltMsaaRender ) == ImageUsage::RT_COLOUR_ATTACHMENT );

        // Stepping down from MSAA to 0 samples restores SHADER_READ and original mipMappingState.
        const TextureDescriptor singleSampleRender = RenderTarget::BuildRenderTextureDescriptor( colourAtt, 0u );
        CHECK( singleSampleRender._msaaSamples == 0u );
        CHECK( singleSampleRender._mipMappingState == MipMappingState::AUTO );
        CHECK( HasUsageFlagSet( singleSampleRender, ImageUsage::SHADER_READ ) );
        CHECK_FALSE( HasUsageFlagSet( singleSampleRender, ImageUsage::RT_RESOLVE_TARGET ) );
        CHECK( vkTexture::InitialUsage( singleSampleRender ) == ImageUsage::SHADER_READ );
    }

    TEST_CASE( "Vulkan view barriers use the view's layer units", "[render_smoke][texture]" )
    {
        ImageSubRange input{ ._mipLevels = { 1u, 2u }, ._layerRange = { 2u, 3u } };
        VkImageSubresourceRange range = vkTexture::GetViewSubresourceRange(
            TextureType::TEXTURE_CUBE_ARRAY, input, VK_IMAGE_ASPECT_COLOR_BIT );
        CHECK( range.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT );
        CHECK( range.baseMipLevel == 1u );
        CHECK( range.levelCount == 2u );
        CHECK( range.baseArrayLayer == 12u );
        CHECK( range.layerCount == 18u );

        input._mipLevels = { 0u, ALL_MIPS };
        input._layerRange = { 37u, 1u };
        range = vkTexture::GetViewSubresourceRange( TextureType::TEXTURE_2D_ARRAY, input, VK_IMAGE_ASPECT_DEPTH_BIT );
        CHECK( range.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT );
        CHECK( range.levelCount == VK_REMAINING_MIP_LEVELS );
        CHECK( range.baseArrayLayer == 37u );
        CHECK( range.layerCount == 1u );

        input._layerRange = { 2u, ALL_LAYERS };
        range = vkTexture::GetViewSubresourceRange( TextureType::TEXTURE_CUBE_ARRAY, input, VK_IMAGE_ASPECT_COLOR_BIT );
        CHECK( range.baseArrayLayer == 12u );
        CHECK( range.layerCount == VK_REMAINING_ARRAY_LAYERS );
    }

    TEST_CASE( "Immediate submission failures stop later work until reinitialization", "[render_smoke][submission]" )
    {
        VKImmediateSubmitStatus status{};
        CHECK_FALSE( status.failed() );
        CHECK( status.record( VK_SUCCESS ) );
        CHECK_FALSE( status.failed() );
        CHECK_FALSE( status.record( VK_ERROR_OUT_OF_HOST_MEMORY ) );
        CHECK( status.failed() );
        CHECK( status.record( VK_SUCCESS ) );
        CHECK( status.failed() );
        status.reset();
        CHECK_FALSE( status.failed() );
        CHECK_FALSE( status.record( VK_ERROR_DEVICE_LOST ) );
        CHECK( status.failed() );
    }

    TEST_CASE( "Per-node dirty ranges remain pending independently in every ring slot", "[render_smoke][per_node]" )
    {
        using Range = RenderPassExecutor::BufferUpdateRange;
        std::array<Range, 4> slots{};
        Range pending{ 0u, 9u };

        CHECK( (RenderPassExecutor::TakeBufferUpdateRange( pending, slots, 1u ) == Range{ 0u, 9u }) );
        CHECK( pending.range() == 0u );
        CHECK( slots[1].range() == 0u );
        CHECK( (slots[0] == Range{ 0u, 9u }) );
        CHECK( (slots[2] == Range{ 0u, 9u }) );
        CHECK( (slots[3] == Range{ 0u, 9u }) );

        pending = { 20u, 23u };
        CHECK( (RenderPassExecutor::TakeBufferUpdateRange( pending, slots, 1u ) == Range{ 20u, 23u }) );
        CHECK( (slots[0] == Range{ 0u, 23u }) );
        CHECK( (slots[2] == Range{ 0u, 23u }) );
        CHECK( (slots[3] == Range{ 0u, 23u }) );
        CHECK( RenderPassExecutor::TakeBufferUpdateRange( pending, slots, 1u ).range() == 0u );
        CHECK( (RenderPassExecutor::TakeBufferUpdateRange( pending, slots, 2u ) == Range{ 0u, 23u }) );

        pending = { 4u, 5u };
        CHECK( (RenderPassExecutor::TakeBufferUpdateRange( pending, slots, 2u ) == Range{ 4u, 5u }) );
        CHECK( (RenderPassExecutor::TakeBufferUpdateRange( pending, slots, 0u ) == Range{ 0u, 23u }) );
        CHECK( (RenderPassExecutor::TakeBufferUpdateRange( pending, slots, 1u ) == Range{ 4u, 5u }) );
    }

    TEST_CASE( "Per-node upload starts align without dropping the dirty range", "[render_smoke][per_node]" )
    {
        using Range = RenderPassExecutor::BufferUpdateRange;
        Range aligned{ 5u, 7u };
        aligned.alignStart( 12u, 16u );
        CHECK( (aligned == Range{ 4u, 7u }) );
        CHECK( aligned.range() == 4u );

        aligned = { 7u, 8u };
        aligned.alignStart( 128u, 256u );
        CHECK( (aligned == Range{ 6u, 8u }) );
        aligned = { 3u, 3u };
        aligned.alignStart( 4u, 256u );
        CHECK( (aligned == Range{ 0u, 3u }) );
        aligned = { 0u, 3u };
        aligned.alignStart( 4u, 256u );
        CHECK( (aligned == Range{ 0u, 3u }) );
    }

    TEST_CASE( "Per-node player slots outlast Vulkan's bounded in-flight frames", "[render_smoke][per_node]" )
    {
        CHECK( RenderPassExecutor::BufferQueueLengthForPlayers( 0u ) ==
               RenderPassExecutor::BufferQueueLengthForPlayers( 1u ) );

        for ( U8 players = 1u; players <= Config::MAX_LOCAL_PLAYER_COUNT; ++players )
        {
            const U16 length = RenderPassExecutor::BufferQueueLengthForPlayers( players );
            RingBuffer ring{ length };
            vector<I32> lastUsedFrame( length, -1 );
            for ( I32 frame = 0; frame < 20; ++frame )
            {
                for ( U8 player = 0u; player < players; ++player )
                {
                    ring.incQueue();
                    const U16 slot = ring.queueIndex();
                    if ( lastUsedFrame[slot] >= 0 )
                    {
                        CHECK( frame - lastUsedFrame[slot] >= Config::MAX_FRAMES_IN_FLIGHT );
                    }
                    lastUsedFrame[slot] = frame;
                }
            }
        }
    }

    TEST_CASE( "Separate-write ring indices stay in range and read the oldest write", "[renderer][ring_buffer]" )
    {
        constexpr U16 length = 6u;
        RingBufferSeparateWrite ahead{ length, true, true };
        RingBufferSeparateWrite behind{ length, true, false };
        vector<I32> writtenAt( length, -1 );
        for ( I32 frame = 0; frame < 3 * length; ++frame )
        {
            CHECK( ahead.queueWriteIndex() < length );
            CHECK( ahead.queueWriteIndex() == (ahead.queueReadIndex() + 1u) % length );
            REQUIRE( behind.queueWriteIndex() < length );
            writtenAt[behind.queueWriteIndex()] = frame;
            const I32 readFrame = writtenAt[behind.queueReadIndex()];
            if ( frame >= length )
            {
                CHECK( frame - readFrame == length - 1 );
            }
            ahead.incQueue();
            behind.incQueue();
        }
    }

    TEST_CASE( "Frame-slot idle stats count idles and track total and worst duration", "[renderer][profiling]" )
    {
        FrameSlotIdleStats stats{};
        stats.record( 300u );
        stats.record( 1200u );
        stats.record( 0u );
        CHECK( stats._idleCount == 3u );
        CHECK( stats._totalUS == 1500u );
        CHECK( stats._maxUS == 1200u );
        CHECK( stats.windowFrames( 0u ) == 1u );
        CHECK( stats.windowFrames( 64u ) == 64u );

        stats.resetAtFrame( 64u );
        CHECK( stats._idleCount == 0u );
        CHECK( stats._totalUS == 0u );
        CHECK( stats._maxUS == 0u );
        CHECK( stats._baselineFrame == 64u );
        CHECK( stats.windowFrames( 64u ) == 1u );
        CHECK( stats.windowFrames( 128u ) == 64u );
    }

    TEST_CASE( "GPU pass timings sum by command buffer name across frames", "[renderer][profiling]" )
    {
        using Name = GPUPassTimingTable::Name;
        GPUPassTimingTable table{};

        const std::array<Name, 3> names{ Name{ "Shadow" }, Name{ "Display" }, Name{ "Shadow" } };
        const std::array<F32, 4> frame0{ 0.f, 2.f, 5.f, 6.f };
        AccumulateGPUPassTimings( frame0, names, table );

        REQUIRE( table._frameCount == 1u );
        REQUIRE( table._entryCount == 2u );
        CHECK( table._entries[0]._name == Name{ "Shadow" } );
        CHECK( table._entries[0]._totalMS == Catch::Approx( 3.0 ) );
        CHECK( table._entries[1]._name == Name{ "Display" } );
        CHECK( table._entries[1]._totalMS == Catch::Approx( 3.0 ) );

        // Out-of-order timestamps clamp to zero instead of subtracting time.
        const std::array<F32, 4> frame1{ 0.f, 1.f, 0.5f, 1.5f };
        AccumulateGPUPassTimings( frame1, names, table );
        CHECK( table._frameCount == 2u );
        CHECK( table._entries[0]._totalMS == Catch::Approx( 5.0 ) );
        CHECK( table._entries[1]._totalMS == Catch::Approx( 3.0 ) );

        // Too few timestamps for the supplied names: the frame is ignored.
        const std::array<F32, 3> truncated{ 0.f, 1.f, 2.f };
        AccumulateGPUPassTimings( truncated, names, table );
        CHECK( table._frameCount == 2u );

        table.reset();
        CHECK( table._frameCount == 0u );
        CHECK( table._entryCount == 0u );
    }

    TEST_CASE( "GPU scope names drop per-instance decorations", "[renderer][profiling]" )
    {
        CHECK( NormalizeGPUScopeName( " - MainPass" ) == "MainPass" );
        CHECK( NormalizeGPUScopeName( "Custom pass ( SHADOW - Light 3 )" ) == "Custom pass" );
        CHECK( NormalizeGPUScopeName( "Post Render pass for stage [ DISPLAY ]" ) == "Post Render pass for stage" );
        CHECK( NormalizeGPUScopeName( "HiZ Construct & Cull" ) == "HiZ Construct & Cull" );
        CHECK( NormalizeGPUScopeName( "MainPass V1 L0 P0" ) == "MainPass V1 L0 P0" );
        CHECK( NormalizeGPUScopeName( "MainPass V1 L0 P1" ) != NormalizeGPUScopeName( "MainPass V1 L0 P0" ) );
        CHECK( NormalizeGPUScopeName( "MainPass V1 L8 P0" ) == "MainPass V1 L8 P0" );
        CHECK( NormalizeGPUScopeName( " - " ).empty() );
        CHECK( NormalizeGPUScopeName( "" ).empty() );
    }

    TEST_CASE( "Indirect command pass snapshots outlast in-flight frames", "[renderer][indirect][frame_lifetime]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        constexpr size_t slotCount = Tracker::QUEUE_LENGTH;
        constexpr size_t passCount = 9u;
        constexpr size_t pageCount = 2u;
        constexpr size_t playerCount = Config::MAX_LOCAL_PLAYER_COUNT;
        std::array<Tracker, playerCount> trackers{};
        std::array<std::array<std::array<std::array<I32, passCount>, slotCount>, pageCount>, playerCount> lastUse{};
        for ( auto& player : lastUse )
        {
            for ( auto& page : player )
            {
                for ( auto& slot : page )
                {
                    slot.fill( -1 );
                }
            }
        }

        const std::array<U16, 5u> passes{ 2u, 1u, 0u, 8u, 1u };
        for ( I32 frame = 0; frame < 20; ++frame )
        {
            for ( size_t player = 0u; player < playerCount; ++player )
            {
                if ( player > 0u && frame % 3 == 1 )
                {
                    continue;
                }
                Tracker& tracker = trackers[player];
                CHECK_FALSE( tracker.beginFrame() );
                U16 frameSlot = U16_MAX;
                for ( size_t i = 0u; i < passes.size(); ++i )
                {
                    const Tracker::Allocation allocation = tracker.acquire( passes[i], tracker.passCapacity() );
                    CHECK( allocation._pageIndex == (i == passes.size() - 1u ? 1u : 0u) );
                    CHECK_FALSE( allocation._overflow );
                    REQUIRE( allocation._pageIndex < pageCount );
                    REQUIRE( allocation._queueIndex < slotCount );
                    if ( frameSlot == U16_MAX )
                    {
                        frameSlot = allocation._queueIndex;
                    }
                    CHECK( allocation._queueIndex == frameSlot );
                    I32& previous = lastUse[player][allocation._pageIndex][allocation._queueIndex][passes[i]];
                    if ( previous >= 0 )
                    {
                        CHECK( frame - previous > Config::MAX_FRAMES_IN_FLIGHT );
                    }
                    previous = frame;
                }
            }
        }
    }

    TEST_CASE( "Indirect command pages reset for sparse and repeated passes", "[renderer][indirect][frame_lifetime]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        const std::array<std::array<U16, 6u>, 8u> framePasses{ {
            std::array<U16, 6u>{ { 2u, 1u, 0u, 8u, 1u, U16_MAX } },
            std::array<U16, 6u>{ { 0u, U16_MAX, U16_MAX, U16_MAX, U16_MAX, U16_MAX } },
            std::array<U16, 6u>{ { U16_MAX, U16_MAX, U16_MAX, U16_MAX, U16_MAX, U16_MAX } },
            std::array<U16, 6u>{ { 8u, 8u, 8u, U16_MAX, U16_MAX, U16_MAX } },
            std::array<U16, 6u>{ { 1u, 2u, U16_MAX, U16_MAX, U16_MAX, U16_MAX } },
            std::array<U16, 6u>{ { 2u, 1u, 0u, 8u, U16_MAX, U16_MAX } },
            std::array<U16, 6u>{ { 1u, 1u, 2u, 2u, U16_MAX, U16_MAX } },
            std::array<U16, 6u>{ { U16_MAX, U16_MAX, U16_MAX, U16_MAX, U16_MAX, U16_MAX } }
        } };

        Tracker tracker;
        for ( size_t frame = 0u; frame < framePasses.size() * 3u; ++frame )
        {
            CHECK_FALSE( tracker.beginFrame() );
            std::array<size_t, 9u> passUses{};
            for ( const U16 pass : framePasses[frame % framePasses.size()] )
            {
                if ( pass == U16_MAX )
                {
                    continue;
                }
                const Tracker::Allocation allocation = tracker.acquire( pass, tracker.passCapacity() );
                CHECK( allocation._pageIndex == passUses[pass]++ );
                CHECK_FALSE( allocation._overflow );
                CHECK( allocation._queueIndex == (frame + 1u) % Tracker::QUEUE_LENGTH );
            }
        }
    }

    TEST_CASE( "Oversized indirect passes use distinct reusable pages", "[renderer][indirect][frame_lifetime]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        Tracker tracker{};
        std::array<std::array<I32, Tracker::QUEUE_LENGTH>, 2u> lastOverflowUse{};
        for ( auto& page : lastOverflowUse )
        {
            page.fill( -1 );
        }

        const U32 capacity = tracker.passCapacity();
        for ( I32 frame = 0; frame < 20; ++frame )
        {
            // Oversized passes keep using overflow pages, so the demand they raise only takes effect from the next frame
            const bool grew = tracker.beginFrame( capacity );
            CHECK_FALSE( grew );
            CHECK( tracker.passCapacity() == capacity );
            const Tracker::Allocation normal = tracker.acquire( 2u, capacity );
            const Tracker::Allocation firstOverflow = tracker.acquire( 2u, capacity + 1u );
            const Tracker::Allocation repeatedNormal = tracker.acquire( 2u, 1u );
            const Tracker::Allocation secondOverflow = tracker.acquire( 8u, capacity + 2u );
            const Tracker::Allocation otherNormal = tracker.acquire( 8u, 0u );

            CHECK_FALSE( normal._overflow );
            CHECK( normal._pageIndex == 0u );
            CHECK_FALSE( repeatedNormal._overflow );
            CHECK( repeatedNormal._pageIndex == 1u );
            CHECK_FALSE( otherNormal._overflow );
            CHECK( otherNormal._pageIndex == 0u );
            CHECK( firstOverflow._overflow );
            CHECK( firstOverflow._pageIndex == 0u );
            CHECK( secondOverflow._overflow );
            CHECK( secondOverflow._pageIndex == 1u );

            for ( const Tracker::Allocation allocation : { firstOverflow, secondOverflow } )
            {
                REQUIRE( allocation._queueIndex < Tracker::QUEUE_LENGTH );
                CHECK( allocation._queueIndex == normal._queueIndex );
                I32& previous = lastOverflowUse[allocation._pageIndex][allocation._queueIndex];
                if ( previous >= 0 )
                {
                    CHECK( frame - previous > Config::MAX_FRAMES_IN_FLIGHT );
                }
                previous = frame;
            }
        }
    }

    TEST_CASE( "Indirect command collection rebases oversized pass packages", "[renderer][indirect][frame_lifetime]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        constexpr U16 passIndex = 5u;
        constexpr U32 passCapacity = 8192u;
        DrawCommandContainer commands{};
        std::array<RenderPackage, 3u> packages{};

        for ( const bool overflow : { false, true } )
        {
            const std::array<U32, 3u> perPassCounts{{
                passCapacity - 2u, overflow ? 2u : 1u, 1u
            }};
            U32 recordings = 0u;
            const U32 startOffset = Tracker::CollectCommands( passCapacity, passIndex, commands, [&]( const U32 baseOffset )
            {
                ++recordings;
                for ( size_t pass = 0u; pass < packages.size(); ++pass )
                {
                    packages[pass].drawCmdOffset( baseOffset + to_U32( commands.size() ) );
                    for ( U32 i = 0u; i < perPassCounts[pass]; ++i )
                    {
                        IndirectIndexedDrawCommand& cmd = commands.emplace_back();
                        cmd.indexCount = to_U32( pass ) + 1u;
                    }
                }
            }, [] { return size_t{ 0u }; } );

            const U32 expectedCount = passCapacity + (overflow ? 1u : 0u);
            CHECK( recordings == (overflow ? 2u : 1u) );
            CHECK( startOffset == (overflow ? 0u : passCapacity * passIndex) );
            REQUIRE( commands.size() == expectedCount );
            CHECK( packages[0].drawCmdOffset() == startOffset );
            CHECK( packages[1].drawCmdOffset() == startOffset + perPassCounts[0] );
            CHECK( packages[2].drawCmdOffset() == startOffset + perPassCounts[0] + perPassCounts[1] );
            CHECK( commands.front().indexCount == 1u );
            CHECK( commands[perPassCounts[0]].indexCount == 2u );
            CHECK( commands.back().indexCount == 3u );
        }

        constexpr U32 requiredCount = 8193u;
        const std::array<std::pair<size_t, U32>, 6u> alignments{{
            { 1u, 8193u }, { 4u, 8193u }, { 16u, 8196u },
            { 24u, 8196u }, { 256u, 8256u }, { 4096u, 9216u }
        }};
        for ( const auto& [alignment, expectedCapacity] : alignments )
        {
            CAPTURE( alignment );
            U32 capacity = 0u;
            REQUIRE( Tracker::TryOverflowCapacity( requiredCount, alignment, SIZE_MAX, capacity ) );
            CHECK( capacity == expectedCapacity );
            CHECK( (to_size( capacity ) * sizeof( IndirectIndexedDrawCommand )) % alignment == 0u );
            const size_t requiredBytes = to_size( capacity ) * sizeof( IndirectIndexedDrawCommand );
            CHECK( Tracker::TryOverflowCapacity( requiredCount, alignment, requiredBytes, capacity ) );
            CHECK_FALSE( Tracker::TryOverflowCapacity( requiredCount, alignment, requiredBytes - 1u, capacity ) );
        }
        U32 capacity = 0u;
        CHECK_FALSE( Tracker::TryOverflowCapacity( requiredCount, 0u, SIZE_MAX, capacity ) );
        CHECK_FALSE( Tracker::TryOverflowCapacity( 0u, 256u, SIZE_MAX, capacity ) );
        CHECK_FALSE( Tracker::TryOverflowCapacity( U32_MAX, 256u, SIZE_MAX, capacity ) );
    }

    TEST_CASE( "Indirect command pass capacity follows the high-water demand", "[renderer][indirect][capacity]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        Tracker tracker;
        const U32 initial = tracker.passCapacity();
        CHECK( initial == Config::NodeCapacity::INITIAL_NODE_CAPACITY );
        CHECK_FALSE( tracker.beginFrame() );

        // Demand within the capacity never changes it
        CHECK_FALSE( tracker.acquire( 0u, initial )._overflow );
        CHECK_FALSE( tracker.beginFrame() );
        CHECK( tracker.passCapacity() == initial );

        // A frame past the old 8192 node limit overflows once, and the capacity only follows at the next frame start
        constexpr U32 demand = 30000u;
        CHECK( tracker.acquire( 1u, demand )._overflow );
        CHECK( tracker.passCapacity() == initial );
        REQUIRE( tracker.beginFrame() );
        const U32 grown = tracker.passCapacity();
        CHECK( grown >= demand );

        // The same demand is now served by regular pages and the capacity stays put, including when the demand drops
        for ( const U32 frameDemand : { demand, demand, U32{ 10u }, demand - 1u, U32{ 0u }, demand } )
        {
            CHECK_FALSE( tracker.beginFrame() );
            CHECK( tracker.passCapacity() == grown );
            CHECK_FALSE( tracker.acquire( 1u, frameDemand )._overflow );
        }

        // Past the grown capacity it grows again
        CHECK( tracker.acquire( 1u, grown + 1u )._overflow );
        REQUIRE( tracker.beginFrame() );
        CHECK( tracker.passCapacity() > grown );
    }

    TEST_CASE( "Indirect command pass capacity respects the device limit", "[renderer][indirect][capacity]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        Tracker tracker;
        const U32 initial = tracker.passCapacity();
        constexpr U32 limit = 20000u;

        CHECK_FALSE( tracker.beginFrame( limit ) );
        CHECK( tracker.acquire( 0u, 50000u )._overflow );
        REQUIRE( tracker.beginFrame( limit ) );
        CHECK( tracker.passCapacity() == limit );

        // Demand beyond the limit keeps using overflow pages without churning the regular ones
        for ( I32 frame = 0; frame < 4; ++frame )
        {
            CHECK( tracker.acquire( 0u, 50000u )._overflow );
            CHECK_FALSE( tracker.beginFrame( limit ) );
            CHECK( tracker.passCapacity() == limit );
        }

        // A limit below the current capacity never shrinks it
        CHECK( tracker.acquire( 0u, 50000u )._overflow );
        CHECK_FALSE( tracker.beginFrame( initial / 2u ) );
        CHECK( tracker.passCapacity() == limit );
    }

    TEST_CASE( "Indirect command collection counts patch records when choosing the page", "[renderer][indirect][capacity]" )
    {
        using Tracker = RenderPassExecutor::IndirectCommandBufferTracker;
        constexpr U32 passCapacity = 1024u;
        constexpr U16 passIndex = 3u;
        DrawCommandContainer commands{};

        for ( const U32 patchRecords : { 0u, 24u, 25u, 4096u } )
        {
            CAPTURE( patchRecords );
            U32 recordings = 0u;
            const U32 startOffset = Tracker::CollectCommands( passCapacity, passIndex, commands, [&]( const U32 )
            {
                ++recordings;
                for ( U32 i = 0u; i < 1000u; ++i )
                {
                    commands.emplace_back();
                }
            }, [&] { return size_t{ patchRecords }; } );

            const bool fits = 1000u + patchRecords <= passCapacity;
            CHECK( recordings == (fits ? 1u : 2u) );
            CHECK( startOffset == (fits ? passCapacity * passIndex : 0u) );
            CHECK( commands.size() == 1000u );
        }
    }

    TEST_CASE( "High-water capacity only grows and keeps headroom", "[renderer][capacity]" )
    {
        CHECK( HighWaterCapacity( 4096u, 0u ) == 4096u );
        CHECK( HighWaterCapacity( 4096u, 4096u ) == 4096u );
        CHECK( HighWaterCapacity( 0u, 0u ) == 0u );

        constexpr size_t granularity = Config::NodeCapacity::GROWTH_GRANULARITY;
        for ( const size_t demand : { size_t{ 1u }, size_t{ 1025u }, size_t{ 8192u }, size_t{ 8193u }, size_t{ 100000u }, size_t{ 1u } << 24u } )
        {
            CAPTURE( demand );
            const size_t grown = HighWaterCapacity( 0u, demand );
            CHECK( grown >= demand );
            CHECK( grown >= Config::NodeCapacity::INITIAL_NODE_CAPACITY );
            CHECK( grown % granularity == 0u );
            // Steady demand never regrows
            CHECK( HighWaterCapacity( grown, demand ) == grown );
            CHECK( HighWaterCapacity( grown, grown ) == grown );
        }

        // Demand that wanders below a settled capacity does not reallocate. Demand above it grows again.
        const size_t settled = HighWaterCapacity( 0u, 10000u );
        for ( const size_t demand : { size_t{ 9000u }, size_t{ 9800u }, size_t{ 10000u }, size_t{ 9500u }, size_t{ 10000u } } )
        {
            CHECK( HighWaterCapacity( settled, demand ) == settled );
        }
        CHECK( HighWaterCapacity( settled, settled + 1u ) > settled );
    }

    TEST_CASE( "Render bins reserve past the legacy node limit and keep their capacity", "[renderer][render_bin][capacity]" )
    {
        RenderBin bin;
        CHECK( bin.getBinSize() == 0u );
        CHECK( bin.empty() );

        constexpr U32 nodeCount = 20000u;
        bin.reserveForAppend( nodeCount );
        const U32 capacity = bin.capacity();
        CHECK( capacity >= nodeCount );

        // A steady scene refills the same storage every frame
        for ( I32 frame = 0; frame < 5; ++frame )
        {
            bin.clear();
            bin.reserveForAppend( nodeCount );
            CHECK( bin.capacity() == capacity );
            bin.reserveForAppend( 10u );
            CHECK( bin.capacity() == capacity );
        }

        bin.clear();
        bin.reserveForAppend( capacity + 1u );
        CHECK( bin.capacity() > capacity );
    }

    TEST_CASE( "Visible node list grows past the legacy node limit and keeps its capacity", "[renderer][capacity]" )
    {
        constexpr size_t nodeCount = 8192u * 3u + 17u;
        VisibleNodeList<> list;
        CHECK( list.size() == 0u );

        list.reserveForAppend( nodeCount );
        const size_t capacity = list.capacity();
        CHECK( capacity >= nodeCount );

        for ( I32 frame = 0; frame < 3; ++frame )
        {
            list.reset();
            list.reserveForAppend( nodeCount );
            CHECK( list.capacity() == capacity );
            for ( size_t i = 0u; i < nodeCount; ++i )
            {
                VisibleNode node{};
                node._distanceToCameraSq = to_F32( i );
                list.append( node );
            }
            list.settle();
            REQUIRE( list.size() == nodeCount );
            CHECK( list.capacity() == capacity );
            CHECK( list.node( 0u )._distanceToCameraSq == 0.f );
            CHECK( list.node( nodeCount - 1u )._distanceToCameraSq == to_F32( nodeCount - 1u ) );
        }

        VisibleNodeList<> copy;
        copy = list;
        REQUIRE( copy.size() == nodeCount );
        CHECK( copy.node( nodeCount / 2u )._distanceToCameraSq == to_F32( nodeCount / 2u ) );
    }

    TEST_CASE( "Visible node list parallel appends within the reserved bound do not reallocate", "[renderer][capacity][threading]" )
    {
        constexpr size_t threadCount = 8u;
        constexpr size_t perThread = 6000u;
        constexpr size_t nodeCount = threadCount * perThread;

        VisibleNodeList<> list;
        list.reserveForAppend( nodeCount );
        const size_t capacity = list.capacity();

        std::vector<std::thread> threads;
        for ( size_t t = 0u; t < threadCount; ++t )
        {
            threads.emplace_back( [&list, t]
            {
                for ( size_t i = 0u; i < perThread; ++i )
                {
                    VisibleNode node{};
                    node._distanceToCameraSq = to_F32( t * perThread + i );
                    list.append( node );
                }
            } );
        }
        for ( std::thread& thread : threads )
        {
            thread.join();
        }
        list.settle();

        REQUIRE( list.size() == nodeCount );
        CHECK( list.capacity() == capacity );
        std::vector<U8> seen( nodeCount, 0u );
        for ( size_t i = 0u; i < nodeCount; ++i )
        {
            ++seen[to_size( list.node( i )._distanceToCameraSq )];
        }
        CHECK( std::ranges::all_of( seen, []( const U8 count ) { return count == 1u; } ) );
    }

    TEST_CASE( "Visible node list never drops nodes appended past the reserved bound", "[renderer][capacity][threading]" )
    {
        constexpr size_t threadCount = 8u;
        constexpr size_t perThread = 5000u;
        constexpr size_t nodeCount = threadCount * perThread;

        VisibleNodeList<> list;
        // A bound that is far too small, as if nodes were added to the scene while it was culled
        list.reserveForAppend( 100u );
        const size_t reserved = list.capacity();
        REQUIRE( reserved < nodeCount );

        std::vector<std::thread> threads;
        for ( size_t t = 0u; t < threadCount; ++t )
        {
            threads.emplace_back( [&list, t]
            {
                for ( size_t i = 0u; i < perThread; ++i )
                {
                    VisibleNode node{};
                    node._distanceToCameraSq = to_F32( t * perThread + i );
                    list.append( node );
                }
            } );
        }
        for ( std::thread& thread : threads )
        {
            thread.join();
        }
        list.settle();

        REQUIRE( list.size() == nodeCount );
        CHECK( list.capacity() >= nodeCount );
        std::vector<U8> seen( nodeCount, 0u );
        for ( size_t i = 0u; i < nodeCount; ++i )
        {
            ++seen[to_size( list.node( i )._distanceToCameraSq )];
        }
        CHECK( std::ranges::all_of( seen, []( const U8 count ) { return count == 1u; } ) );

        // The next frame sizes itself from what was seen, so nothing spills again
        const size_t grown = list.capacity();
        list.reset();
        list.reserveForAppend( nodeCount );
        CHECK( list.capacity() == grown );
    }

    TEST_CASE( "Vulkan rendering attachments discard resolve state between passes", "[render_smoke][render_target]" )
    {
        VkRenderingAttachmentInfo info{};
        vkRenderTarget::ResetAttachmentInfo( info );
        info.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        info.resolveImageView = reinterpret_cast<VkImageView>( &info );
        info.resolveImageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;

        vkRenderTarget::ResetAttachmentInfo( info );
        CHECK( info.sType == VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO );
        CHECK( info.imageLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL );
        CHECK( info.resolveMode == VK_RESOLVE_MODE_NONE );
        CHECK( info.resolveImageView == VK_NULL_HANDLE );
        CHECK( info.resolveImageLayout == VK_IMAGE_LAYOUT_UNDEFINED );
        CHECK( info.loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR );
    }

    TEST_CASE( "Vulkan render passes load retained attachments before resolving", "[render_smoke][render_target]" )
    {
        for ( const bool clear : { false, true } )
        {
            for ( const bool resolve : { false, true } )
            {
                for ( const bool keep : { false, true } )
                {
                    CAPTURE( clear, resolve, keep );
                    VkRenderingAttachmentInfo info{};
                    vkRenderTarget::ConfigureAttachmentLoadStore( info, clear, resolve, keep );
                    CHECK( info.loadOp == ( clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD ) );
                    CHECK( info.storeOp == ( resolve && !keep ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                                                              : VK_ATTACHMENT_STORE_OP_STORE ) );
                }
            }
        }

        VkRenderingAttachmentInfo retainedPass{};
        vkRenderTarget::ConfigureAttachmentLoadStore( retainedPass, true, true, true );
        REQUIRE( retainedPass.storeOp == VK_ATTACHMENT_STORE_OP_STORE );

        VkRenderingAttachmentInfo finalPass{};
        vkRenderTarget::ConfigureAttachmentLoadStore( finalPass, false, true, false );
        CHECK( finalPass.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD );
        CHECK( finalPass.storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE );
    }

    TEST_CASE( "Vulkan retained attachments transition only their rendered mip", "[render_smoke][render_target]" )
    {
        using Transition = vkTexture::TransitionType;
        for ( const U16 mip : { U16{ 0u }, U16{ 1u }, U16{ 5u } } )
        {
            for ( const bool depth : { false, true } )
            {
                CAPTURE( mip, depth );
                const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
                const VkImageSubresourceRange range = vkRenderTarget::GetAttachmentTransitionRange( aspect, mip );
                CHECK( range.aspectMask == aspect );
                CHECK( range.baseMipLevel == mip );
                CHECK( range.levelCount == 1u );
                CHECK( range.baseArrayLayer == 0u );
                CHECK( range.layerCount == VK_REMAINING_ARRAY_LAYERS );

                VkImageMemoryBarrier2 toAttachment{};
                VkImageMemoryBarrier2 toRead{};
                vkTexture::TransitionTexture( depth ? Transition::SHADER_READ_TO_DEPTH_ATTACHMENT : Transition::SHADER_READ_TO_COLOUR_ATTACHMENT,
                                              range, {}, toAttachment );
                vkTexture::TransitionTexture( depth ? Transition::DEPTH_ATTACHMENT_TO_SHADER_READ : Transition::COLOUR_ATTACHMENT_TO_SHADER_READ,
                                              range, {}, toRead );
                CHECK( toAttachment.oldLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL );
                CHECK( toAttachment.newLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL );
                CHECK( toRead.oldLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL );
                CHECK( toRead.newLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL );
                CHECK( toRead.subresourceRange.baseMipLevel == mip );
                CHECK( toRead.subresourceRange.levelCount == 1u );
                CHECK( toRead.subresourceRange.layerCount == VK_REMAINING_ARRAY_LAYERS );
            }
        }
    }

    TEST_CASE( "Vulkan resolve targets return to shader-read after a pass", "[render_smoke][render_target]" )
    {
        CHECK( vkRenderTarget::ResolveTargetUsage( true ) == RTUsageTracker::Layout::ATTACHMENT );
        CHECK( vkRenderTarget::ResolveTargetUsage( false ) == RTUsageTracker::Layout::SHADER_READ );

        for ( const bool depth : { false, true } )
        {
            VkImageSubresourceRange range
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0u,
                .levelCount = 1u,
                .baseArrayLayer = 0u,
                .layerCount = 1u
            };
            if ( depth )
            {
                range.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            }
            VkImageMemoryBarrier2 endBarrier{};
            vkTexture::TransitionTexture( depth ? vkTexture::TransitionType::DEPTH_ATTACHMENT_TO_SHADER_READ
                                                : vkTexture::TransitionType::COLOUR_ATTACHMENT_TO_SHADER_READ,
                                          range, { ._name = "resolve", ._isResolveImage = true }, endBarrier );
            CHECK( endBarrier.oldLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL );
            CHECK( endBarrier.newLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL );

            VkImageMemoryBarrier2 beginBarrier{};
            vkTexture::TransitionTexture( depth ? vkTexture::TransitionType::SHADER_READ_TO_DEPTH_ATTACHMENT
                                                : vkTexture::TransitionType::SHADER_READ_TO_COLOUR_ATTACHMENT,
                                          range, { ._name = "resolve", ._isResolveImage = true }, beginBarrier );
            CHECK( beginBarrier.oldLayout == endBarrier.newLayout );
            CHECK( beginBarrier.newLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL );
        }
    }

    TEST_CASE( "Vulkan attachment blits restore layouts and attachment load access", "[render_smoke][image_barrier]" )
    {
        using Transition = vkTexture::TransitionType;
        for ( const bool depth : { false, true } )
        {
            for ( const bool isResolve : { false, true } )
            {
                CAPTURE( depth, isResolve );
                const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
                const VkImageSubresourceRange range
                {
                    .aspectMask = aspect,
                    .baseMipLevel = 2u,
                    .levelCount = 1u,
                    .baseArrayLayer = 3u,
                    .layerCount = 1u
                };
                const VkAccessFlags2 attachmentAccess = depth
                    ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                    : VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                const VkPipelineStageFlags2 attachmentStages = depth
                    ? VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                    : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

                const std::array cases
                {
                    std::pair
                    {
                        depth ? Transition::ATTACHMENT_TO_BLIT_READ_DEPTH : Transition::ATTACHMENT_TO_BLIT_READ_COLOUR,
                        depth ? Transition::BLIT_READ_TO_ATTACHMENT_DEPTH : Transition::BLIT_READ_TO_ATTACHMENT_COLOUR
                    },
                    std::pair
                    {
                        depth ? Transition::ATTACHMENT_TO_BLIT_WRITE_DEPTH : Transition::ATTACHMENT_TO_BLIT_WRITE_COLOUR,
                        depth ? Transition::BLIT_WRITE_TO_ATTACHMENT_DEPTH : Transition::BLIT_WRITE_TO_ATTACHMENT_COLOUR
                    }
                };
                for ( size_t i = 0u; i < cases.size(); ++i )
                {
                    const bool read = i == 0u;
                    const VkAccessFlags2 transferAccess = read ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT;
                    const VkImageLayout transferLayout = read ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    VkImageMemoryBarrier2 before{};
                    VkImageMemoryBarrier2 after{};
                    const vkTexture::NamedVKImage image{ ._name = "attachment", ._isResolveImage = isResolve };
                    vkTexture::TransitionTexture( cases[i].first, range, image, before );
                    vkTexture::TransitionTexture( cases[i].second, range, image, after );
                    CHECK( before.oldLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL );
                    CHECK( before.newLayout == transferLayout );
                    CHECK( after.oldLayout == transferLayout );
                    CHECK( after.newLayout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL );
                    CHECK( ( before.srcAccessMask & attachmentAccess ) == attachmentAccess );
                    CHECK( ( before.srcStageMask & attachmentStages ) == attachmentStages );
                    CHECK( ( before.dstAccessMask & transferAccess ) == transferAccess );
                    CHECK( ( after.srcAccessMask & transferAccess ) == transferAccess );
                    CHECK( ( after.dstAccessMask & attachmentAccess ) == attachmentAccess );
                    CHECK( ( after.dstStageMask & attachmentStages ) == attachmentStages );
                    CHECK( before.subresourceRange.baseMipLevel == range.baseMipLevel );
                    CHECK( before.subresourceRange.baseArrayLayer == range.baseArrayLayer );
                    CHECK( after.subresourceRange.aspectMask == range.aspectMask );
                    CHECK( after.subresourceRange.levelCount == range.levelCount );
                    CHECK( after.subresourceRange.layerCount == range.layerCount );
                }
            }
        }
    }

    TEST_CASE( "Vulkan shader-read transitions do not infer layout from resolve usage", "[render_smoke][image_barrier]" )
    {
        using Transition = vkTexture::TransitionType;
        struct TransitionCase
        {
            Transition _type;
            VkImageLayout _oldLayout;
            VkImageLayout _newLayout;
        };
        constexpr std::array cases
        {
            TransitionCase{ Transition::UNDEFINED_TO_SHADER_READ, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL },
            TransitionCase{ Transition::SHADER_READ_TO_SHADER_WRITE, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL },
            TransitionCase{ Transition::SHADER_READ_TO_SHADER_READ_WRITE, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL },
            TransitionCase{ Transition::SHADER_READ_TO_BLIT_READ, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
            TransitionCase{ Transition::SHADER_READ_TO_BLIT_WRITE, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL },
            TransitionCase{ Transition::BLIT_READ_TO_SHADER_READ, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL },
            TransitionCase{ Transition::BLIT_WRITE_TO_SHADER_READ, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL },
            TransitionCase{ Transition::SHADER_READ_TO_COPY_READ, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
            TransitionCase{ Transition::SHADER_READ_TO_COPY_WRITE, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL },
            TransitionCase{ Transition::COPY_READ_TO_SHADER_READ, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL },
            TransitionCase{ Transition::COPY_WRITE_TO_SHADER_READ, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL }
        };
        constexpr VkImageSubresourceRange range
        {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 2u,
            .levelCount = 1u,
            .baseArrayLayer = 3u,
            .layerCount = 1u
        };
        for ( const TransitionCase& test : cases )
        {
            INFO( vkTexture::Names::transitionType[to_base( test._type )] );
            for ( const bool isResolve : { false, true } )
            {
                INFO( isResolve );
                VkImageMemoryBarrier2 barrier{};
                vkTexture::TransitionTexture( test._type, range, { ._name = "image", ._isResolveImage = isResolve }, barrier );
                CHECK( barrier.oldLayout == test._oldLayout );
                CHECK( barrier.newLayout == test._newLayout );
                CHECK( barrier.subresourceRange.baseMipLevel == range.baseMipLevel );
                CHECK( barrier.subresourceRange.baseArrayLayer == range.baseArrayLayer );
                if ( test._oldLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL )
                {
                    CHECK( ( barrier.srcAccessMask & VK_ACCESS_2_SHADER_READ_BIT ) != 0u );
                }
                if ( test._newLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL )
                {
                    CHECK( ( barrier.dstAccessMask & VK_ACCESS_2_SHADER_READ_BIT ) != 0u );
                }
            }
        }
    }

    TEST_CASE( "Vulkan transitions name only read accesses on a READ_ONLY_OPTIMAL side", "[render_smoke][image_barrier]" )
    {
        // Accesses the validation layers expect for VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL (BestPractices-ImageBarrierAccessLayout)
        constexpr VkAccessFlags2 readOnlyAccess = VK_ACCESS_2_INPUT_ATTACHMENT_READ_BIT
                                                | VK_ACCESS_2_SHADER_READ_BIT
                                                | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
                                                | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                                | VK_ACCESS_2_COLOR_ATTACHMENT_READ_NONCOHERENT_BIT_EXT
                                                | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
                                                | VK_ACCESS_2_SHADER_STORAGE_READ_BIT
                                                | VK_ACCESS_2_SHADER_BINDING_TABLE_READ_BIT_KHR;
        constexpr VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };
        for ( U8 i = 0u; i < to_base( vkTexture::TransitionType::COUNT ); ++i )
        {
            const vkTexture::TransitionType type = static_cast<vkTexture::TransitionType>( i );
            INFO( vkTexture::Names::transitionType[i] );
            for ( const bool isResolve : { false, true } )
            {
                INFO( isResolve );
                VkImageMemoryBarrier2 barrier{};
                vkTexture::TransitionTexture( type, range, { ._name = "image", ._isResolveImage = isResolve }, barrier );
                if ( barrier.oldLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL )
                {
                    CHECK( ( barrier.srcAccessMask & ~readOnlyAccess ) == 0u );
                }
                if ( barrier.newLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL )
                {
                    CHECK( ( barrier.dstAccessMask & ~readOnlyAccess ) == 0u );
                }
            }
        }
    }

    TEST_CASE( "Vulkan initializes sampleable attachments in shader-read layout", "[render_smoke][image_barrier]" )
    {
        TextureDescriptor descriptor{};
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::SHADER_READ );

        AddImageUsageFlag( descriptor, ImageUsage::RT_COLOUR_ATTACHMENT );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::SHADER_READ );
        AddImageUsageFlag( descriptor, ImageUsage::RT_RESOLVE_TARGET );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::SHADER_READ );
        RemoveImageUsageFlag( descriptor, ImageUsage::SHADER_READ );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::RT_RESOLVE_TARGET );
        RemoveImageUsageFlag( descriptor, ImageUsage::RT_RESOLVE_TARGET );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::RT_COLOUR_ATTACHMENT );

        RemoveImageUsageFlag( descriptor, ImageUsage::RT_COLOUR_ATTACHMENT );
        AddImageUsageFlag( descriptor, ImageUsage::RT_DEPTH_ATTACHMENT );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::RT_DEPTH_ATTACHMENT );
        AddImageUsageFlag( descriptor, ImageUsage::RT_RESOLVE_TARGET );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::RT_RESOLVE_TARGET );
        AddImageUsageFlag( descriptor, ImageUsage::SHADER_READ );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::SHADER_READ );
        RemoveImageUsageFlag( descriptor, ImageUsage::SHADER_READ );
        RemoveImageUsageFlag( descriptor, ImageUsage::RT_RESOLVE_TARGET );
        RemoveImageUsageFlag( descriptor, ImageUsage::RT_DEPTH_ATTACHMENT );
        AddImageUsageFlag( descriptor, ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT );
        CHECK( vkTexture::InitialUsage( descriptor ) == ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT );
    }

    TEST_CASE( "Vulkan initializes every sampled attachment subresource before shader reads", "[render_smoke][image_barrier]" )
    {
        TextureDescriptor descriptor{};
        for ( const GFXImagePacking packing : { GFXImagePacking::NORMALIZED, GFXImagePacking::DEPTH, GFXImagePacking::DEPTH_STENCIL } )
        {
            descriptor._packing = packing;
            const vkTexture::InitialClearPlan plan = vkTexture::MakeInitialClearPlan( descriptor );
            CHECK( plan._range.aspectMask == vkTexture::GetAspectFlags( descriptor ) );
            CHECK( plan._range.baseMipLevel == 0u );
            CHECK( plan._range.levelCount == VK_REMAINING_MIP_LEVELS );
            CHECK( plan._range.baseArrayLayer == 0u );
            CHECK( plan._range.layerCount == VK_REMAINING_ARRAY_LAYERS );
            CHECK( plan._isDepthStencil == ( packing != GFXImagePacking::NORMALIZED ) );
            CHECK( plan._depthStencil.depth == ToDeviceDepth( 1.f ) );
            CHECK( plan._depthStencil.stencil == 0u );
            CHECK( plan._colour.float32[0] == 0.f );
            CHECK( plan._colour.float32[1] == 0.f );
            CHECK( plan._colour.float32[2] == 0.f );
            CHECK( plan._colour.float32[3] == 0.f );

            for ( const bool isResolve : { false, true } )
            {
                VkImageMemoryBarrier2 before{};
                VkImageMemoryBarrier2 after{};
                vkTexture::TransitionTexture( vkTexture::TransitionType::UNDEFINED_TO_COPY_WRITE, plan._range,
                                              { ._name = "initial clear", ._isResolveImage = isResolve }, before );
                vkTexture::TransitionTexture( vkTexture::TransitionType::COPY_WRITE_TO_SHADER_READ, plan._range,
                                              { ._name = "initial clear", ._isResolveImage = isResolve }, after );
                CHECK( before.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED );
                CHECK( before.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
                CHECK( ( before.dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT ) != 0u );
                CHECK( after.oldLayout == before.newLayout );
                CHECK( after.newLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL );
                CHECK( ( after.srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT ) != 0u );
                CHECK( ( after.dstAccessMask & VK_ACCESS_2_SHADER_READ_BIT ) != 0u );
            }
        }
    }

    TEST_CASE( "Render debug scopes clear the active entry without exceeding the stack", "[render_smoke][debug_scope]" )
    {
        GFXDevice::ClearDebugMessages();
        SCOPE_EXIT
        {
            GFXDevice::ClearDebugMessages();
        };

        for ( U32 i = 0u; i < Config::MAX_DEBUG_SCOPE_DEPTH; ++i )
        {
            GFXDevice::PushDebugMessage( "scope", i );
        }
        REQUIRE( GFXDevice::s_debugScopeDepth == Config::MAX_DEBUG_SCOPE_DEPTH );

        for ( U32 i = Config::MAX_DEBUG_SCOPE_DEPTH; i > 0u; --i )
        {
            CHECK( GFXDevice::s_debugScope[i - 1u]._id == i - 1u );
            GFXDevice::PopDebugMessage();
            CHECK( GFXDevice::s_debugScopeDepth == i - 1u );
            CHECK( GFXDevice::s_debugScope[i - 1u]._name == nullptr );
            CHECK( GFXDevice::s_debugScope[i - 1u]._id == U32_MAX );
        }
    }

    TEST_CASE( "Render debug scopes keep a separate stack per recording thread", "[render_smoke][debug_scope]" )
    {
        // The main thread holds a scope open, as a splash frame does, while two loader threads push and pop at once.
        GFXDevice::ClearDebugMessages();
        SCOPE_EXIT
        {
            GFXDevice::ClearDebugMessages();
        };
        GFXDevice::PushDebugMessage( "main", 0u );

        constexpr U32 iterationCount = 2000u;
        std::atomic_bool mismatch{ false };
        std::atomic<size_t> started{ 0u };
        std::array<std::thread, 2u> recorders;
        for ( size_t t = 0u; t < recorders.size(); ++t )
        {
            recorders[t] = std::thread( [&, id = to_U32( t + 1u )]
            {
                if ( GFXDevice::s_debugScopeDepth != 0u )
                {
                    mismatch.store( true );
                }
                started.fetch_add( 1u );
                while ( started.load() < recorders.size() )
                {
                    std::this_thread::yield();
                }

                for ( U32 iteration = 0u; iteration < iterationCount; ++iteration )
                {
                    GFXDevice::AddDebugMessage( "loader", id );
                    for ( U32 depth = 0u; depth < Config::MAX_DEBUG_SCOPE_DEPTH; ++depth )
                    {
                        GFXDevice::PushDebugMessage( "loader", id );
                    }
                    bool valid = GFXDevice::s_debugScopeDepth == Config::MAX_DEBUG_SCOPE_DEPTH &&
                                 GFXDevice::s_lastInsertedDebugMessage._id == id;
                    for ( const DebugScope& scope : GFXDevice::s_debugScope )
                    {
                        valid = valid && scope._id == id;
                    }
                    for ( U32 depth = 0u; depth < Config::MAX_DEBUG_SCOPE_DEPTH; ++depth )
                    {
                        GFXDevice::PopDebugMessage();
                    }
                    if ( !valid || GFXDevice::s_debugScopeDepth != 0u )
                    {
                        mismatch.store( true );
                    }
                }
            } );
        }
        for ( std::thread& recorder : recorders )
        {
            recorder.join();
        }

        CHECK_FALSE( mismatch.load() );
        REQUIRE( GFXDevice::s_debugScopeDepth == 1u );
        CHECK( GFXDevice::s_debugScope[0]._id == 0u );
        GFXDevice::PopDebugMessage();
        CHECK( GFXDevice::s_debugScopeDepth == 0u );
    }

    TEST_CASE( "Vulkan images allow VMA to choose dedicated or pooled memory", "[render_smoke][allocation]" )
    {
        const VmaAllocationCreateInfo info = vkTexture::ImageAllocationInfo();
        CHECK( info.usage == VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE );
        CHECK( ( info.flags & VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT ) == 0u );
    }

    TEST_CASE( "VMA debug logging survives configuration round trips and missing keys", "[render_smoke][allocation][configuration]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const TemporaryDirectory temporary{ "divide-vma-config" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();
        const ResourcePath path{ directory.string() };
        {
            std::ofstream missing{ directory / "missing.xml" };
            missing << "<config><debug><renderer/></debug></config>";
            REQUIRE( missing.good() );
        }
        {
            std::ofstream enabled{ directory / "enabled.xml" };
            enabled << "<config><debug><renderer><enableVMADebugLogging>true</enableVMADebugLogging>"
                       "</renderer></debug></config>";
            REQUIRE( enabled.good() );
        }

        Configuration defaults{};
        REQUIRE( XML::loadFromXML( defaults, path, "missing.xml" ) );
        CHECK_FALSE( defaults.debug.renderer.enableVMADebugLogging );

        Configuration config{};
        REQUIRE( XML::loadFromXML( config, path, "enabled.xml" ) );
        REQUIRE( config.debug.renderer.enableVMADebugLogging );
        config.debug.renderer.enableVMADebugLogging = false;
        REQUIRE( XML::saveToXML( config, path, "saved-disabled.xml" ) );
        Configuration savedDisabled{};
        REQUIRE( XML::loadFromXML( savedDisabled, path, "saved-disabled.xml" ) );
        CHECK_FALSE( savedDisabled.debug.renderer.enableVMADebugLogging );

        config.debug.renderer.enableVMADebugLogging = true;
        REQUIRE( XML::saveToXML( config, path, "saved-enabled.xml" ) );
        Configuration savedEnabled{};
        REQUIRE( XML::loadFromXML( savedEnabled, path, "saved-enabled.xml" ) );
        CHECK( savedEnabled.debug.renderer.enableVMADebugLogging );
    }

    TEST_CASE( "VMA trace arguments are evaluated only while logging is enabled", "[render_smoke][allocation]" )
    {
        const bool previous = g_enableVMADebugLogging.exchange( false, std::memory_order_relaxed );
        SCOPE_EXIT
        {
            g_enableVMADebugLogging.store( previous, std::memory_order_relaxed );
        };
        I32 evaluations = 0;
        VMA_DEBUG_LOG( "VMA logging gate {}", ++evaluations );
        CHECK( evaluations == 0 );
        g_enableVMADebugLogging.store( true, std::memory_order_relaxed );
        VMA_DEBUG_LOG( "VMA logging gate {}", ++evaluations );
        CHECK( evaluations == 1 );
    }

    TEST_CASE( "Device-fault capture requires smoke mode, its extension and feature", "[render_smoke][device_fault]" )
    {
        CHECK( VKDevice::CanEnableDeviceFault( true, true, true ) );
        CHECK_FALSE( VKDevice::CanEnableDeviceFault( false, true, true ) );
        CHECK_FALSE( VKDevice::CanEnableDeviceFault( true, false, true ) );
        CHECK_FALSE( VKDevice::CanEnableDeviceFault( true, true, false ) );
    }

    TEST_CASE( "Vulkan smoke readback accepts only single-sample RGBA8 scene images", "[render_smoke][readback]" )
    {
        CHECK( vkTexture::SupportsSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, 1u, 1u ) );
        CHECK( vkTexture::SupportsSmokeReadback( VK_FORMAT_R8G8B8A8_SRGB, VK_SAMPLE_COUNT_1_BIT, 1u, 1u ) );
        CHECK( vkTexture::SupportsSmokeReadback( VK_FORMAT_B8G8R8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, 1u, 1u ) );
        CHECK( vkTexture::SupportsSmokeReadback( VK_FORMAT_B8G8R8A8_SRGB, VK_SAMPLE_COUNT_1_BIT, 1u, 1u ) );
        CHECK_FALSE( vkTexture::SupportsSmokeReadback( VK_FORMAT_R16G16B16A16_SFLOAT, VK_SAMPLE_COUNT_1_BIT, 1u, 1u ) );
        CHECK_FALSE( vkTexture::SupportsSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_4_BIT, 1u, 1u ) );
        CHECK_FALSE( vkTexture::SupportsSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, 2u, 1u ) );
        CHECK_FALSE( vkTexture::SupportsSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, 1u, 2u ) );
    }

    TEST_CASE( "Vulkan frame timestamps convert masked ticks to milliseconds", "[renderer][vulkan]" )
    {
        CHECK( VKSwapChain::TimestampDeltaMS( 100u, 200u, 0u, 1.f ) == 0.f );
        CHECK( VKSwapChain::TimestampDeltaMS( 0u, 2'000'000u, 64u, 1.f ) == Catch::Approx( 2.f ) );
        CHECK( VKSwapChain::TimestampDeltaMS( 0u, 1'000'000u, 64u, 10.f ) == Catch::Approx( 10.f ) );
        // A 32-bit counter wrapping between the two samples still yields the forward delta.
        CHECK( VKSwapChain::TimestampDeltaMS( 0xFFFFFF00ull, 0x00000100ull, 32u, 1.f ) == Catch::Approx( 0x200 * 1e-6 ) );
    }

    TEST_CASE( "Vulkan editor readback transitions directly from the last screen pass", "[render_smoke][readback]" )
    {
        CHECK( VKSwapChain::ScreenPassInitialLayout( true, false, false ) == VK_IMAGE_LAYOUT_UNDEFINED );
        CHECK( VKSwapChain::ScreenPassInitialLayout( true, false, true ) == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR );
        CHECK( VKSwapChain::ScreenPassInitialLayout( true, true, true ) == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
        CHECK( VKSwapChain::ScreenPassInitialLayout( true, true, false ) == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
        CHECK( VKSwapChain::ScreenPassInitialLayout( false, true, true ) == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR );
        CHECK( VKSwapChain::ScreenPassInitialLayout( false, true, false ) == VK_IMAGE_LAYOUT_UNDEFINED );

        for ( const bool capture : { false, true } )
        {
            const VkImageMemoryBarrier2 barrier = VKSwapChain::SmokePresentBarrier( VK_NULL_HANDLE, capture );
            CHECK( barrier.sType == VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 );
            CHECK( barrier.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED );
            CHECK( barrier.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED );
            CHECK( barrier.srcStageMask == VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT );
            CHECK( barrier.srcAccessMask == VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT );
            CHECK( barrier.oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
            CHECK( barrier.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT );
            CHECK( barrier.subresourceRange.levelCount == 1u );
            CHECK( barrier.subresourceRange.layerCount == 1u );
            CHECK( barrier.newLayout == ( capture ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ) );
            CHECK( barrier.dstStageMask == ( capture ? VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT : VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT ) );
            CHECK( barrier.dstAccessMask == ( capture ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_NONE ) );
        }
    }

    TEST_CASE( "Vulkan editor readback converts swapchain pixels and image origin", "[render_smoke][readback]" )
    {
        CHECK( VKSwapChain::SupportsSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM ) );
        CHECK( VKSwapChain::SupportsSmokeReadback( VK_FORMAT_R8G8B8A8_SRGB ) );
        CHECK( VKSwapChain::SupportsSmokeReadback( VK_FORMAT_B8G8R8A8_UNORM ) );
        CHECK( VKSwapChain::SupportsSmokeReadback( VK_FORMAT_B8G8R8A8_SRGB ) );
        CHECK( VKSwapChain::SupportsSmokeReadback( VK_FORMAT_A2B10G10R10_UNORM_PACK32 ) );
        CHECK( VKSwapChain::SupportsSmokeReadback( VK_FORMAT_A2R10G10B10_UNORM_PACK32 ) );
        CHECK_FALSE( VKSwapChain::SupportsSmokeReadback( VK_FORMAT_R16G16B16A16_SFLOAT ) );

        const std::array<Byte, 16> bgra
        {{
            Byte{ 3 }, Byte{ 2 }, Byte{ 1 }, Byte{ 255 }, Byte{ 6 }, Byte{ 5 }, Byte{ 4 }, Byte{ 255 },
            Byte{ 9 }, Byte{ 8 }, Byte{ 7 }, Byte{ 255 }, Byte{ 12 }, Byte{ 11 }, Byte{ 10 }, Byte{ 255 }
        }};
        const std::array<Byte, 16> expected
        {{
            Byte{ 7 }, Byte{ 8 }, Byte{ 9 }, Byte{ 255 }, Byte{ 10 }, Byte{ 11 }, Byte{ 12 }, Byte{ 255 },
            Byte{ 1 }, Byte{ 2 }, Byte{ 3 }, Byte{ 255 }, Byte{ 4 }, Byte{ 5 }, Byte{ 6 }, Byte{ 255 }
        }};
        std::array<Byte, 16> converted{};
        REQUIRE( VKSwapChain::ConvertSmokeReadback( VK_FORMAT_B8G8R8A8_SRGB, 2u, 2u, bgra, converted ) );
        CHECK( converted == expected );
        REQUIRE( VKSwapChain::ConvertSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM, 2u, 2u, expected, converted ) );
        CHECK( converted[0] == Byte{ 1 } );
        CHECK( converted[2] == Byte{ 3 } );
        CHECK( converted[8] == Byte{ 7 } );

        const std::array<Byte, 4> expectedPacked{{ Byte{ 255 }, Byte{ 128 }, Byte{ 0 }, Byte{ 170 } }};
        for ( const VkFormat format : { VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2R10G10B10_UNORM_PACK32 } )
        {
            const U32 pixel = ( 2u << 30u ) | ( 512u << 10u ) |
                              ( format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? 1023u : 1023u << 20u );
            const std::array<U32, 1> source{ pixel };
            std::array<Byte, 4> output{};
            REQUIRE( VKSwapChain::ConvertSmokeReadback( format, 1u, 1u, std::as_bytes( std::span{ source } ), output ) );
            CHECK( output == expectedPacked );
        }

        const auto unchanged = converted;
        CHECK_FALSE( VKSwapChain::ConvertSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM, 0u, 2u, bgra, converted ) );
        CHECK_FALSE( VKSwapChain::ConvertSmokeReadback( VK_FORMAT_R8G8B8A8_UNORM, 3u, 2u, bgra, converted ) );
        CHECK_FALSE( VKSwapChain::ConvertSmokeReadback( VK_FORMAT_R16G16B16A16_SFLOAT, 2u, 2u, bgra, converted ) );
        CHECK( converted == unchanged );
    }

    TEST_CASE( "Compute workgroup support treats device limits as inclusive maxima", "[compute][device_limits]" )
    {
        DeviceInformation info{};
        info._maxWorkgroupSize[0] = 256u;
        info._maxWorkgroupSize[1] = 128u;
        info._maxWorkgroupSize[2] = 64u;
        info._maxWorkgroupInvocations = 256u;

        CHECK( SupportsComputeWorkgroup( info, 1u, 1u, 1u ) );
        CHECK( SupportsComputeWorkgroup( info, 256u, 1u, 1u ) );
        CHECK( SupportsComputeWorkgroup( info, 16u, 16u, 1u ) );
        CHECK( SupportsComputeWorkgroup( info, 2u, 2u, 64u ) );

        CHECK_FALSE( SupportsComputeWorkgroup( info, 0u, 1u, 1u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( info, 1u, 0u, 1u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( info, 1u, 1u, 0u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( info, 257u, 1u, 1u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( info, 1u, 129u, 1u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( info, 1u, 1u, 65u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( info, 32u, 32u, 1u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( info, 16u, 8u, 4u ) );

        // The product is computed in 64 bits so huge per-axis limits cannot wrap the invocation check.
        info._maxWorkgroupSize[0] = info._maxWorkgroupSize[1] = info._maxWorkgroupSize[2] = U32_MAX;
        info._maxWorkgroupInvocations = 1024u;
        CHECK_FALSE( SupportsComputeWorkgroup( info, 65536u, 65536u, 1u ) );

        // Vulkan's guaranteed minimum limits.
        DeviceInformation vkMinimum{};
        vkMinimum._maxWorkgroupSize[0] = 128u;
        vkMinimum._maxWorkgroupSize[1] = 128u;
        vkMinimum._maxWorkgroupSize[2] = 64u;
        vkMinimum._maxWorkgroupInvocations = 128u;
        CHECK( SupportsComputeWorkgroup( vkMinimum, 8u, 8u, 1u ) );
        CHECK( SupportsComputeWorkgroup( vkMinimum, 64u, 1u, 1u ) );
        CHECK_FALSE( SupportsComputeWorkgroup( vkMinimum, 16u, 16u, 1u ) );
    }

    TEST_CASE( "Compute workgroup fitting clamps a preferred 1D size to the device limits", "[compute][device_limits]" )
    {
        DeviceInformation info{};
        info._maxWorkgroupSize[0] = 1024u;
        info._maxWorkgroupSize[1] = 1024u;
        info._maxWorkgroupSize[2] = 64u;
        info._maxWorkgroupInvocations = 1024u;

        // The preferred size is kept when the device allows it, and rounded down to the granularity otherwise.
        CHECK( FitComputeWorkgroup1D( info, 1024u, 64u ) == 1024u );
        CHECK( FitComputeWorkgroup1D( info, 256u, 64u ) == 256u );
        CHECK( FitComputeWorkgroup1D( info, 1000u, 64u ) == 960u );

        // Either the per-axis or the total-invocation limit can be the tighter one.
        info._maxWorkgroupSize[0] = 512u;
        CHECK( FitComputeWorkgroup1D( info, 1024u, 64u ) == 512u );
        info._maxWorkgroupSize[0] = 1024u;
        info._maxWorkgroupInvocations = 400u;
        CHECK( FitComputeWorkgroup1D( info, 1024u, 64u ) == 384u );

        // Vulkan's guaranteed minimum limits.
        DeviceInformation vkMinimum{};
        vkMinimum._maxWorkgroupSize[0] = 128u;
        vkMinimum._maxWorkgroupSize[1] = 128u;
        vkMinimum._maxWorkgroupSize[2] = 64u;
        vkMinimum._maxWorkgroupInvocations = 128u;
        CHECK( FitComputeWorkgroup1D( vkMinimum, 1024u, 64u ) == 128u );
        CHECK( SupportsComputeWorkgroup( vkMinimum, FitComputeWorkgroup1D( vkMinimum, 1024u, 64u ), 1u, 1u ) );

        // A limit below the granularity is returned unrounded and still fits; unusable limits never produce a zero-sized group.
        vkMinimum._maxWorkgroupInvocations = 48u;
        CHECK( FitComputeWorkgroup1D( vkMinimum, 1024u, 64u ) == 48u );
        CHECK( SupportsComputeWorkgroup( vkMinimum, FitComputeWorkgroup1D( vkMinimum, 1024u, 64u ), 1u, 1u ) );
        info._maxWorkgroupSize[0] = 0u;
        CHECK( FitComputeWorkgroup1D( info, 1024u, 64u ) == 1u );
    }

    TEST_CASE( "Instanced draws agree with material indirection requirements", "[instancing][indirection]" )
    {
        for ( const U32 instanceCount : { 0u, 1u, 2u, 64u } )
        {
            const bool drawRequiresInstancing = instanceCount > 1u;
            const bool nonInstancedMaterial = RequiresInstancedIndirection( false, false, instanceCount );
            CHECK( nonInstancedMaterial == drawRequiresInstancing );
            CHECK( IndirectionBaseInstance( nonInstancedMaterial, 37u ) == (drawRequiresInstancing ? 0u : 38u) );

            const bool instancedMaterial = RequiresInstancedIndirection( false, true, instanceCount );
            CHECK( instancedMaterial );
            CHECK( IndirectionBaseInstance( instancedMaterial, 37u ) == 0u );
            CHECK( RequiresInstancedIndirection( true, false, instanceCount ) );
        }

        CHECK( IndirectionBaseInstance( false, 0u ) == 1u );
    }

    TEST_CASE( "Storage-buffer instances carry node identity without per-draw uniforms", "[instancing][indirection][uniforms]" )
    {
        for ( const U32 instanceCount : { 0u, 1u, 2u, 64u } )
        {
            const bool instanced = RequiresInstancedIndirection( false, true, instanceCount );
            CHECK( RequiresUniformIndirection( instanced, false ) );
            CHECK_FALSE( RequiresUniformIndirection( instanced, true ) );
            for ( const U32 nodeIndex : { 0u, 37u, 1024u } )
            {
                CAPTURE( instanceCount, nodeIndex );
                const bool uniformIndirection = RequiresUniformIndirection( instanced, true );
                CHECK( IndirectionBaseInstance( uniformIndirection, nodeIndex ) == nodeIndex + 1u );
                CHECK( IndirectionBaseInstance( RequiresUniformIndirection( instanced, false ), nodeIndex ) == 0u );
                RenderPackage package;
                SetNodeIndirectionIndex( package, uniformIndirection, nodeIndex );
                CHECK( package.pushConstantsCmd()._uniformData->entries().empty() );
                CHECK( package.pushConstantsCmd()._fastData.dataFlags() == PushConstantsStruct::DataFlags::NONE );
            }
        }
        CHECK_FALSE( RequiresUniformIndirection( false, false ) );
        CHECK_FALSE( RequiresUniformIndirection( false, true ) );

        RenderPackage changedMode;
        changedMode.pushConstantsCmd()._uniformData->set( _ID( "unrelated" ), PushConstantType::UINT, 7u );
        SetNodeIndirectionIndex( changedMode, true, 37u );
        SetNodeIndirectionIndex( changedMode, false, 37u );
        const auto& entries = changedMode.pushConstantsCmd()._uniformData->entries();
        REQUIRE( eastl::count_if( entries.begin(), entries.end(), []( const UniformData::Entry& entry )
        {
            return entry._type != PushConstantType::COUNT;
        } ) == 1 );
        CHECK( eastl::none_of( entries.begin(), entries.end(), []( const UniformData::Entry& entry )
        {
            return entry._bindingHash == _ID( "INDIRECT_DATA_IDX" );
        } ) );
        CHECK( entries.front()._bindingHash == _ID( "unrelated" ) );
    }

    TEST_CASE( "Node instance offsets invalidate indirection independently of material identity", "[instancing][indirection][gpu_data]" )
    {
        NodeIndirectionData data{};
        data._transformIDX = 5u;
        data._materialIDX = 9u;
        CHECK_FALSE( data.setInstanceDataOffset( 0u ) );
        CHECK( data.setInstanceDataOffset( 4096u + 123u ) );
        CHECK( data._instanceDataOffset == 4219u );
        CHECK_FALSE( data.setInstanceDataOffset( 4219u ) );
        CHECK( data.setInstanceDataOffset( 0u ) );
        CHECK( data._instanceDataOffset == 0u );
        CHECK( data._transformIDX == 5u );
        CHECK( data._materialIDX == 9u );
        CHECK( data._padding__1 == 0u );
    }

    TEST_CASE( "Light descriptor visibility names match their shader stages", "[descriptors][lighting]" )
    {
        constexpr auto vertex = to_base( ShaderStageVisibility::VERTEX );
        constexpr auto fragment = to_base( ShaderStageVisibility::FRAGMENT );
        constexpr auto compute = to_base( ShaderStageVisibility::COMPUTE );
        constexpr auto fragmentCompute = to_base( ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
        constexpr auto lightBuffer = to_base( ShaderStageVisibility::VERTEX_FRAGMENT_COMPUTE );

        CHECK( fragmentCompute == (fragment | compute) );
        CHECK( (fragmentCompute & vertex) == 0u );
        CHECK( lightBuffer == (vertex | fragment | compute) );
        CHECK( (lightBuffer & to_base( ShaderStageVisibility::GEOMETRY )) == 0u );
        CHECK( to_base( ShaderStageVisibility::COMPUTE_AND_DRAW ) == fragmentCompute );
    }

    namespace Attorney
    {
        class WindowManagerTestAccess
        {
        public:
            static ErrorCode ApplyContextSettings(WindowManager& manager, const bool debug)
            {
                manager._apiSettings._createDebugContext = debug;
                return manager.applyAPISettingsPreCreate(0u, RenderAPI::OpenGL);
            }
        };
    }

    TEST_CASE( "OpenGL debug retries clear no-error context attributes", "[window_context]" )
    {
        platformInitRunListener::PlatformInit();
        const char* previousDriverHint = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
        const std::string previousDriver = previousDriverHint == nullptr ? "" : previousDriverHint;
        const bool hadDriverHint = previousDriverHint != nullptr;
        REQUIRE( SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy") );
        SCOPE_EXIT
        {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            if (hadDriverHint)
            {
                SDL_SetHint(SDL_HINT_VIDEO_DRIVER, previousDriver.c_str());
            }
            else
            {
                SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
            }
        };
        REQUIRE( SDL_InitSubSystem(SDL_INIT_VIDEO) );
        WindowManager manager;
        for (const bool debug : { false, true, false, true })
        {
            REQUIRE( Attorney::WindowManagerTestAccess::ApplyContextSettings(manager, debug) == ErrorCode::NO_ERR );
            int noError = -1;
            int flags = 0;
            REQUIRE( SDL_GL_GetAttribute(SDL_GL_CONTEXT_NO_ERROR, &noError) );
            REQUIRE( SDL_GL_GetAttribute(SDL_GL_CONTEXT_FLAGS, &flags) );
            CHECK( noError == (debug ? 0 : 1) );
            CHECK( ((flags & SDL_GL_CONTEXT_DEBUG_FLAG) != 0) == debug );
        }
    }

    TEST_CASE( "Debug views are only listed while available", "[render_smoke][debug_views]" )
    {
        const auto listed = []( const DebugViewRegistry& registry )
        {
            vector<std::tuple<string, I16, I16, bool>> names;
            registry.getNames( names );
            return names;
        };

        DebugViewRegistry registry;
        bool playing = false;

        const DebugView_ptr conditional = std::make_shared<DebugView>();
        conditional->_name = "conditional";
        conditional->_availability = [&playing]() { return playing; };
        registry.add( conditional );
        conditional->_enabled = true;

        const DebugView_ptr always = std::make_shared<DebugView>();
        always->_name = "always";
        registry.add( always );

        REQUIRE( listed( registry ).size() == 1u );
        CHECK( std::get<0>( listed( registry ).front() ) == "always" );

        playing = true;
        REQUIRE( listed( registry ).size() == 2u );
        CHECK( std::get<0>( listed( registry ).front() ) == "conditional" );
        CHECK( std::get<3>( listed( registry ).front() ) );

        playing = false;
        CHECK( listed( registry ).size() == 1u );
    }

    TEST_CASE( "Removed debug views retain queued uniform data until frame flush", "[render_smoke][debug_views]" )
    {
        DebugViewRegistry registry;
        DebugView_ptr view = std::make_shared<DebugView>();
        view->_shaderData.set( _ID( "layer" ), PushConstantType::INT, I32{ 7 } );
        std::weak_ptr<DebugView> weakView = view;
        DebugView* const raw = registry.add( view );
        registry.add( view );
        GFX::SendPushConstantsCommand command;
        command._uniformData = &view->_shaderData;
        view.reset();

        REQUIRE( registry.remove( raw ) );
        CHECK_FALSE( registry.remove( raw ) );
        CHECK_FALSE( registry.remove( nullptr ) );
        vector<std::tuple<string, I16, I16, bool>> names;
        registry.getNames( names );
        CHECK( names.empty() );
        REQUIRE_FALSE( weakView.expired() );
        REQUIRE( command._uniformData == &weakView.lock()->_shaderData );
        const auto& entries = command._uniformData->entries();
        const auto layer = std::find_if( entries.begin(), entries.end(), []( const auto& entry )
        {
            return entry._bindingHash == _ID( "layer" );
        } );
        REQUIRE( layer != entries.end() );
        I32 layerValue = -1;
        std::memcpy( &layerValue, command._uniformData->data( layer->_range._startOffset ), sizeof( layerValue ) );
        CHECK( layerValue == 7 );

        registry.releaseRetired();
        CHECK( weakView.expired() );
    }

    TEST_CASE( "Vulkan indexed indirect batches require one vertex and one index buffer", "[renderer][indirect_batch]" )
    {
        using enum BufferUsageType;
        CHECK( IndexedIndirectBatchBuffersCompatible( VERTEX_BUFFER, INDEX_BUFFER ) );
        CHECK( IndexedIndirectBatchBuffersCompatible( INDEX_BUFFER, VERTEX_BUFFER ) );
        for ( U8 first = 0u; first < to_base( COUNT ); ++first )
        {
            for ( U8 second = 0u; second < to_base( COUNT ); ++second )
            {
                const auto a = static_cast<BufferUsageType>( first );
                const auto b = static_cast<BufferUsageType>( second );
                const bool expected = ( a == VERTEX_BUFFER && b == INDEX_BUFFER ) ||
                                      ( a == INDEX_BUFFER && b == VERTEX_BUFFER );
                CHECK( IndexedIndirectBatchBuffersCompatible( a, b ) == expected );
            }
        }
    }

    TEST_CASE( "Generic draw commands preserve natural member alignment", "[renderer][indirect_batch]" )
    {
        STATIC_CHECK( sizeof(GenericDrawCommand) == 40u );
        STATIC_CHECK( alignof(GenericDrawCommand) >= alignof(const PoolHandle*) );
        STATIC_CHECK( offsetof(GenericDrawCommand, _sourceBuffers) % alignof(const PoolHandle*) == 0u );
        STATIC_CHECK( offsetof(GenericDrawCommand, _cmd) % alignof(IndirectIndexedDrawCommand) == 0u );

        struct PrefixedCommands
        {
            U8 _prefix = 0u;
            std::array<GenericDrawCommand, 2u> _commands{};
        } prefixed;
        std::array<PoolHandle, 1u> buffers{ PoolHandle{ 1u, 1u } };
        const auto check = [&]( GenericDrawCommand& command )
        {
            REQUIRE( reinterpret_cast<uintptr_t>( &command._sourceBuffers ) % alignof(const PoolHandle*) == 0u );
            command._sourceBuffers = buffers.data();
            const PoolHandle* const& sourceBuffers = command._sourceBuffers;
            CHECK( sourceBuffers == buffers.data() );
        };
        for ( auto& command : prefixed._commands )
        {
            check( command );
        }
        GenericDrawCommandContainer commands;
        commands.resize( 1u );
        check( commands[0] );
        commands.resize( 2u );
        for ( auto& command : commands )
        {
            check( command );
        }
    }

    TEST_CASE( "Indirect draw batches preserve adjacent submission state", "[renderer][indirect_batch]" )
    {
        std::array<UniformData, 3u> uniforms;
        std::array<PoolHandle, 2u> buffers{ PoolHandle{ 1u, 1u }, PoolHandle{ 2u, 1u } };
        std::array<PoolHandle, 2u> otherBuffers{ PoolHandle{ 1u, 1u }, PoolHandle{ 3u, 1u } };
        std::array<GFX::SendPushConstantsCommand*, 3u> pushes{};
        std::array<GFX::DrawCommand*, 3u> commandsByDraw{};
        std::array<GenericDrawCommand*, 3u> draws{};
        GFX::CommandBuffer commands;
        for ( size_t i = 0u; i < draws.size(); ++i )
        {
            uniforms[i].set( 7u, PushConstantType::UINT, 5u );
            pushes[i] = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( commands );
            pushes[i]->_uniformData = &uniforms[i];
            commandsByDraw[i] = GFX::EnqueueCommand<GFX::DrawCommand>( commands );
            GenericDrawCommand& draw = commandsByDraw[i]->_drawCommands.emplace_back();
            draw._sourceBuffers = buffers.data();
            draw._sourceBuffersCount = to_U16( buffers.size() );
            draw._commandOffset = 10u + to_U32( i );
            draw._cmd.indexCount = 3u;
            draw._cmd.baseInstance = 100u + to_U32( i );
            enableOption( draw, CmdRenderOptions::RENDER_INDIRECT );
            draws[i] = &draw;
        }

        GenericDrawCommand batch{};
        const auto collect = [&]( const bool shaderCompatible = true, const U32 maxDrawCount = 16u )
        {
            return GFX::CollectIndirectDrawBatch( commands.commands(), 1u, shaderCompatible, maxDrawCount, batch );
        };

        SECTION( "matching draws use their original indirect records without modifying queued commands" )
        {
            REQUIRE( collect() == 4u );
            CHECK( batch._drawCount == 3u );
            CHECK( batch._commandOffset == 10u );
            CHECK( batch._sourceBuffers == buffers.data() );
            for ( const GenericDrawCommand* draw : draws )
            {
                CHECK( draw->_drawCount == 1u );
            }
        }
        SECTION( "a later mismatch ends the batch without skipping the rest" )
        {
            draws[2]->_sourceBuffers = otherBuffers.data();
            REQUIRE( collect() == 2u );
            CHECK( batch._drawCount == 2u );
        }
        SECTION( "a shader that reads draw index is never batched" )
        {
            CHECK( collect( false ) == 0u );
        }
        SECTION( "buffer handles and indirect offsets must match" )
        {
            draws[1]->_sourceBuffers = otherBuffers.data();
            CHECK( collect() == 0u );
            draws[1]->_sourceBuffers = buffers.data();
            draws[1]->_sourceBuffersCount = 1u;
            CHECK( collect() == 0u );
            draws[1]->_sourceBuffersCount = 2u;
            draws[1]->_commandOffset = 12u;
            CHECK( collect() == 0u );
            draws[0]->_commandOffset = U32_MAX;
            draws[1]->_commandOffset = 0u;
            CHECK( collect() == 0u );
        }
        SECTION( "render options and draw shape must be eligible" )
        {
            enableOption( *draws[1], CmdRenderOptions::RENDER_WIREFRAME );
            CHECK( collect() == 0u );
            disableOption( *draws[1], CmdRenderOptions::RENDER_WIREFRAME );
            disableOption( *draws[1], CmdRenderOptions::RENDER_INDIRECT );
            CHECK( collect() == 0u );
            enableOption( *draws[1], CmdRenderOptions::RENDER_INDIRECT );
            draws[1]->_cmd.instanceCount = 2u;
            CHECK( collect() == 0u );
            draws[1]->_cmd.instanceCount = 0u;
            CHECK( collect() == 0u );
            draws[1]->_cmd.instanceCount = 1u;
            draws[1]->_drawCount = 2u;
            CHECK( collect() == 0u );
            draws[1]->_drawCount = 1u;
            draws[1]->_cmd.indexCount = 0u;
            CHECK( collect() == 0u );
        }
        SECTION( "device limits retain the backend's strict draw-count bound" )
        {
            CHECK( collect( true, 2u ) == 0u );
            REQUIRE( collect( true, 3u ) == 2u );
            CHECK( batch._drawCount == 2u );
            REQUIRE( collect( true, 4u ) == 4u );
            CHECK( batch._drawCount == 3u );
        }
        SECTION( "uniform values are compared when the batch is collected" )
        {
            REQUIRE( collect() == 4u );
            uniforms[1].set( 7u, PushConstantType::UINT, 6u );
            CHECK( collect() == 0u );
            uniforms[1].set( 7u, PushConstantType::UINT, 5u );
            CHECK( collect() == 4u );
            pushes[1]->_uniformData = nullptr;
            CHECK( collect() == 0u );
        }
        SECTION( "uniform binding metadata and payload lengths must match" )
        {
            UniformData differentBinding;
            differentBinding.set( 8u, PushConstantType::UINT, 5u );
            pushes[1]->_uniformData = &differentBinding;
            CHECK( collect() == 0u );

            UniformData differentType;
            differentType.set( 7u, PushConstantType::INT, 5u );
            pushes[1]->_uniformData = &differentType;
            CHECK( collect() == 0u );

            UniformData differentLength;
            const std::array<U32, 2u> values{ 5u, 5u };
            differentLength.set( 7u, PushConstantType::UINT, values.data(), values.size() );
            pushes[1]->_uniformData = &differentLength;
            CHECK( collect() == 0u );
        }
        SECTION( "fast constants compare flags and exact bytes" )
        {
            pushes[0]->_fastData.data[0] = MAT4_ZERO;
            pushes[1]->_fastData.data[0] = MAT4_ZERO;
            pushes[0]->_fastData.computeFlags();
            CHECK( collect() == 0u );
            pushes[1]->_fastData.computeFlags();
            pushes[1]->_fastData.data[0].mat[0] = -0.f;
            CHECK( collect() == 0u );
            pushes[1]->_fastData.data[0].mat[0] = 0.f;
            REQUIRE( collect() == 2u );
        }
        SECTION( "an intervening command stops batching" )
        {
            GFX::MemoryBarrierCommand barrier;
            GFX::CommandBuffer::CommandList interrupted;
            interrupted.push_back( pushes[0] );
            interrupted.push_back( commandsByDraw[0] );
            interrupted.push_back( &barrier );
            interrupted.push_back( pushes[1] );
            interrupted.push_back( commandsByDraw[1] );
            CHECK( GFX::CollectIndirectDrawBatch( interrupted, 1u, true, 16u, batch ) == 0u );
        }
    }

    namespace
    {
        // A legal run of push/draw pairs, so each case edits only the property it exercises
        struct IndirectRunFixture
        {
            static constexpr size_t DRAW_COUNT = 4u;

            std::array<UniformData, DRAW_COUNT> uniforms;
            std::array<PoolHandle, 2u> buffers{ PoolHandle{ 1u, 1u }, PoolHandle{ 2u, 1u } };
            std::array<PoolHandle, 2u> otherBuffers{ PoolHandle{ 1u, 1u }, PoolHandle{ 3u, 1u } };
            std::array<GFX::SendPushConstantsCommand*, DRAW_COUNT> pushes{};
            std::array<GFX::DrawCommand*, DRAW_COUNT> commandsByDraw{};
            std::array<GenericDrawCommand*, DRAW_COUNT> draws{};
            GFX::CommandBuffer commands;

            IndirectRunFixture()
            {
                for ( size_t i = 0u; i < DRAW_COUNT; ++i )
                {
                    uniforms[i].set( 7u, PushConstantType::UINT, 5u );
                    pushes[i] = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( commands );
                    pushes[i]->_uniformData = &uniforms[i];
                    commandsByDraw[i] = GFX::EnqueueCommand<GFX::DrawCommand>( commands );
                    GenericDrawCommand& draw = commandsByDraw[i]->_drawCommands.emplace_back();
                    draw._sourceBuffers = buffers.data();
                    draw._sourceBuffersCount = to_U16( buffers.size() );
                    draw._commandOffset = 10u + to_U32( i );
                    draw._cmd.indexCount = 3u;
                    draw._cmd.baseInstance = 100u + to_U32( i );
                    enableOption( draw, CmdRenderOptions::RENDER_INDIRECT );
                    draws[i] = &draw;
                }
            }

            [[nodiscard]] const GFX::CommandBuffer::CommandList& list() const noexcept
            {
                return commands.commands();
            }
        };
    }

    TEST_CASE( "Draw batching diagnostics bucket record counts", "[renderer][draw_batching]" )
    {
        using Counters = DrawBatchingCounters;
        static_assert( Counters::RECORD_BUCKETS == 8u );

        const std::initializer_list<std::pair<U32, size_t>> expected
        {
            { 0u, 0u }, { 1u, 0u }, { 2u, 1u }, { 3u, 1u }, { 4u, 2u }, { 7u, 2u }, { 8u, 3u }, { 15u, 3u },
            { 16u, 4u }, { 31u, 4u }, { 32u, 5u }, { 63u, 5u }, { 64u, 6u }, { 127u, 6u }, { 128u, 7u }, { U32_MAX, 7u }
        };
        for ( const auto& [records, bucket] : expected )
        {
            INFO( "records=" << records );
            CHECK( Counters::RecordBucket( records ) == bucket );
        }
    }

    TEST_CASE( "Draw batching diagnostics are frame scoped and off unless requested", "[renderer][draw_batching]" )
    {
        IndirectRunFixture fixture;
        const auto observe = [&]( DrawBatchingMetrics& metrics )
        {
            metrics.observeDraw( fixture.list(), 1u, *fixture.commandsByDraw[0], 0u, 0u, GFX::IndirectBatchStop::NEXT_COMMANDS );
        };

        DrawBatchingMetrics metrics;
        CHECK_FALSE( metrics.enabled() );
        observe( metrics );
        CHECK( metrics.current()._drawCommands == 0u );

        metrics.beginFrame( false );
        observe( metrics );
        CHECK( metrics.current()._drawCommands == 0u );
        CHECK( metrics.current()._runs == 0u );

        metrics.beginFrame( true );
        CHECK( metrics.enabled() );
        observe( metrics );
        CHECK( metrics.current()._drawCommands == 1u );
        CHECK( metrics.previous()._drawCommands == 0u );

        metrics.endFrame();
        CHECK( metrics.previous()._drawCommands == 1u );
        metrics.beginFrame( true );
        CHECK( metrics.current()._drawCommands == 0u );
        CHECK( metrics.previous()._drawCommands == 1u );

        metrics.endFrame();
        metrics.beginFrame( false );
        CHECK_FALSE( metrics.enabled() );
        CHECK( metrics.current()._drawCommands == 0u );
        CHECK( metrics.previous()._drawCommands == 0u );
    }

    TEST_CASE( "Indirect draw candidates report their first blocking property", "[renderer][draw_batching]" )
    {
        using Candidate = GFX::IndirectDrawCandidate;

        std::array<PoolHandle, 2u> buffers{ PoolHandle{ 1u, 1u }, PoolHandle{ 2u, 1u } };
        GenericDrawCommand draw{};
        draw._sourceBuffers = buffers.data();
        draw._sourceBuffersCount = to_U16( buffers.size() );
        draw._cmd.indexCount = 3u;
        enableOption( draw, CmdRenderOptions::RENDER_INDIRECT );
        REQUIRE( GFX::ClassifyIndirectDraw( draw ) == Candidate::CANDIDATE );

        SECTION( "render options must be exactly geometry and indirect" )
        {
            enableOption( draw, CmdRenderOptions::RENDER_WIREFRAME );
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::OPTIONS );
            disableOption( draw, CmdRenderOptions::RENDER_WIREFRAME );
            disableOption( draw, CmdRenderOptions::RENDER_INDIRECT );
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::OPTIONS );
            enableOption( draw, CmdRenderOptions::RENDER_INDIRECT );
            disableOption( draw, CmdRenderOptions::RENDER_GEOMETRY );
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::OPTIONS );
        }
        SECTION( "an empty index range" )
        {
            draw._cmd.indexCount = 0u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::NO_INDICES );
        }
        SECTION( "source buffers must be the vertex and index pair" )
        {
            draw._sourceBuffersCount = 1u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::BUFFERS );
            draw._sourceBuffersCount = 2u;
            draw._sourceBuffers = nullptr;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::BUFFERS );
        }
        SECTION( "a draw that already spans several indirect records" )
        {
            draw._drawCount = 2u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::MULTI_RECORD );
        }
        SECTION( "a draw with an instance count other than one" )
        {
            draw._cmd.instanceCount = 2u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::INSTANCED );
            draw._cmd.instanceCount = 0u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::INSTANCED );
        }
        SECTION( "the earliest failing property wins" )
        {
            draw._cmd.instanceCount = 2u;
            draw._drawCount = 2u;
            draw._sourceBuffersCount = 1u;
            draw._cmd.indexCount = 0u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::NO_INDICES );
            draw._cmd.indexCount = 3u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::BUFFERS );
            draw._sourceBuffersCount = 2u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::MULTI_RECORD );
            draw._drawCount = 1u;
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::INSTANCED );
            enableOption( draw, CmdRenderOptions::RENDER_WIREFRAME );
            CHECK( GFX::ClassifyIndirectDraw( draw ) == Candidate::OPTIONS );
        }
    }

    TEST_CASE( "Indirect batch collection reports why a run stopped", "[renderer][draw_batching]" )
    {
        using Stop = GFX::IndirectBatchStop;

        IndirectRunFixture fixture;
        GenericDrawCommand batch{};
        Stop stop = Stop::COUNT;
        const auto collect = [&]( const size_t drawIndex = 1u, const bool shaderCompatible = true, const U32 maxDrawCount = 16u )
        {
            stop = Stop::COUNT;
            return GFX::CollectIndirectDrawBatch( fixture.list(), drawIndex, shaderCompatible, maxDrawCount, batch, &stop );
        };

        SECTION( "a complete run ends at the end of the buffer" )
        {
            CHECK( collect() == 6u );
            CHECK( batch._drawCount == 4u );
            CHECK( stop == Stop::END_OF_BUFFER );
        }
        SECTION( "an intervening command ends the run" )
        {
            GFX::MemoryBarrierCommand barrier;
            GFX::CommandBuffer::CommandList interrupted;
            interrupted.push_back( fixture.pushes[0] );
            interrupted.push_back( fixture.commandsByDraw[0] );
            interrupted.push_back( fixture.pushes[1] );
            interrupted.push_back( fixture.commandsByDraw[1] );
            interrupted.push_back( &barrier );
            interrupted.push_back( fixture.pushes[2] );
            interrupted.push_back( fixture.commandsByDraw[2] );

            stop = Stop::COUNT;
            CHECK( GFX::CollectIndirectDrawBatch( interrupted, 1u, true, 16u, batch, &stop ) == 2u );
            CHECK( batch._drawCount == 2u );
            CHECK( stop == Stop::NEXT_COMMANDS );
        }
        SECTION( "a following draw that cannot be a record ends the run" )
        {
            enableOption( *fixture.draws[1], CmdRenderOptions::RENDER_WIREFRAME );
            CHECK( collect() == 0u );
            CHECK( stop == Stop::NEXT_DRAW );

            disableOption( *fixture.draws[1], CmdRenderOptions::RENDER_WIREFRAME );
            fixture.draws[2]->_drawCount = 2u;
            CHECK( collect() == 2u );
            CHECK( stop == Stop::NEXT_DRAW );
        }
        SECTION( "a following command with several draws ends the run" )
        {
            fixture.commandsByDraw[1]->_drawCommands.emplace_back();
            CHECK( collect() == 0u );
            CHECK( stop == Stop::NEXT_DRAW );
        }
        SECTION( "different source buffers end the run" )
        {
            fixture.draws[2]->_sourceBuffers = fixture.otherBuffers.data();
            CHECK( collect() == 2u );
            CHECK( stop == Stop::BUFFERS );
        }
        SECTION( "indirect records that are not contiguous end the run" )
        {
            fixture.draws[1]->_commandOffset = 12u;
            CHECK( collect() == 0u );
            CHECK( stop == Stop::OFFSET_GAP );
            fixture.draws[1]->_commandOffset = 10u;
            CHECK( collect() == 0u );
            CHECK( stop == Stop::OFFSET_GAP );
        }
        SECTION( "different push constants end the run" )
        {
            fixture.uniforms[2].set( 7u, PushConstantType::UINT, 6u );
            CHECK( collect() == 2u );
            CHECK( stop == Stop::PUSH_DATA );
        }
        SECTION( "the device limit ends the run" )
        {
            CHECK( collect( 1u, true, 3u ) == 2u );
            CHECK( batch._drawCount == 2u );
            CHECK( stop == Stop::DRAW_LIMIT );
        }
        SECTION( "a run that never starts reports so" )
        {
            CHECK( collect( 1u, false ) == 0u );
            CHECK( stop == Stop::NOT_STARTED );
            CHECK( collect( 1u, true, 2u ) == 0u );
            CHECK( stop == Stop::NOT_STARTED );
            CHECK( collect( 0u ) == 0u );
            CHECK( stop == Stop::NOT_STARTED );
            CHECK( collect( 2u ) == 0u );
            CHECK( stop == Stop::NOT_STARTED );
            CHECK( collect( fixture.list().size() ) == 0u );
            CHECK( stop == Stop::NOT_STARTED );

            enableOption( *fixture.draws[0], CmdRenderOptions::RENDER_WIREFRAME );
            CHECK( collect() == 0u );
            CHECK( stop == Stop::NOT_STARTED );
        }
    }

    TEST_CASE( "Draw batching diagnostics count fused and lone draws", "[renderer][draw_batching]" )
    {
        using Candidate = GFX::IndirectDrawCandidate;
        using Stop = GFX::IndirectBatchStop;
        using Counters = DrawBatchingCounters;

        IndirectRunFixture fixture;
        DrawBatchingMetrics metrics;
        metrics.beginFrame( true );

        SECTION( "a fused run is one native call holding every record" )
        {
            GenericDrawCommand batch{};
            Stop stop = Stop::COUNT;
            const size_t consumed = GFX::CollectIndirectDrawBatch( fixture.list(), 1u, true, 16u, batch, &stop );
            REQUIRE( consumed == 6u );

            metrics.observeDraw( fixture.list(), 1u, *fixture.commandsByDraw[0], consumed, batch._drawCount, stop );
            const Counters& counters = metrics.current();
            CHECK( counters._drawCommands == 4u );
            CHECK( counters._genericDraws == 4u );
            CHECK( counters._candidates[to_base( Candidate::CANDIDATE )] == 4u );
            CHECK( counters._nativeCalls == 1u );
            CHECK( counters._indirectCalls == 1u );
            CHECK( counters._indirectRecords == 4u );
            CHECK( counters._recordsPerCall[Counters::RecordBucket( 4u )] == 1u );
            CHECK( counters._collectedRuns == 1u );
            CHECK( counters._collectedRecords == 4u );
            CHECK( counters._runs == 1u );
            CHECK( counters._runStops[to_base( Stop::END_OF_BUFFER )] == 1u );
            CHECK( counters._runNext[to_size( GFX::CommandType::COUNT )] == 1u );
        }
        SECTION( "a lone draw is classified and attributed to the command that ended its run" )
        {
            GFX::MemoryBarrierCommand barrier;
            GFX::CommandBuffer::CommandList interrupted;
            interrupted.push_back( fixture.pushes[0] );
            interrupted.push_back( fixture.commandsByDraw[0] );
            interrupted.push_back( &barrier );

            metrics.observeDraw( interrupted, 1u, *fixture.commandsByDraw[0], 0u, 0u, Stop::NEXT_COMMANDS );
            const Counters& counters = metrics.current();
            CHECK( counters._drawCommands == 1u );
            CHECK( counters._genericDraws == 1u );
            CHECK( counters._candidates[to_base( Candidate::CANDIDATE )] == 1u );
            CHECK( counters._nativeCalls == 1u );
            CHECK( counters._indirectCalls == 1u );
            CHECK( counters._indirectRecords == 1u );
            CHECK( counters._recordsPerCall[0] == 1u );
            CHECK( counters._collectedRuns == 0u );
            CHECK( counters._collectedRecords == 0u );
            CHECK( counters._runs == 1u );
            CHECK( counters._runStops[to_base( Stop::NEXT_COMMANDS )] == 1u );
            CHECK( counters._runNext[to_size( GFX::CommandType::MEMORY_BARRIER )] == 1u );
        }
        SECTION( "a draw that does not follow push constants never starts a run" )
        {
            GFX::MemoryBarrierCommand barrier;
            GFX::CommandBuffer::CommandList list;
            list.push_back( &barrier );
            list.push_back( fixture.commandsByDraw[0] );

            metrics.observeDraw( list, 1u, *fixture.commandsByDraw[0], 0u, 0u, Stop::NEXT_COMMANDS );
            metrics.observeDraw( list, 0u, *fixture.commandsByDraw[0], 0u, 0u, Stop::NEXT_COMMANDS );
            CHECK( metrics.current()._drawCommands == 2u );
            CHECK( metrics.current()._runs == 0u );
        }
        SECTION( "wireframe doubles native calls and multi-record commands count every record" )
        {
            GFX::DrawCommand drawCommand;
            GenericDrawCommand& wireframe = drawCommand._drawCommands.emplace_back();
            wireframe._sourceBuffers = fixture.buffers.data();
            wireframe._sourceBuffersCount = to_U16( fixture.buffers.size() );
            wireframe._cmd.indexCount = 3u;
            enableOption( wireframe, CmdRenderOptions::RENDER_WIREFRAME );

            GenericDrawCommand& multi = drawCommand._drawCommands.emplace_back();
            multi._sourceBuffers = fixture.buffers.data();
            multi._sourceBuffersCount = to_U16( fixture.buffers.size() );
            multi._cmd.indexCount = 3u;
            multi._drawCount = 3u;
            enableOption( multi, CmdRenderOptions::RENDER_WIREFRAME );
            enableOption( multi, CmdRenderOptions::RENDER_INDIRECT );

            metrics.observeDraw( fixture.list(), 1u, drawCommand, 0u, 0u, Stop::NEXT_COMMANDS );
            const Counters& counters = metrics.current();
            CHECK( counters._drawCommands == 1u );
            CHECK( counters._genericDraws == 2u );
            CHECK( counters._candidates[to_base( Candidate::OPTIONS )] == 2u );
            CHECK( counters._nativeCalls == 4u );
            CHECK( counters._indirectCalls == 2u );
            CHECK( counters._indirectRecords == 6u );
            CHECK( counters._recordsPerCall[Counters::RecordBucket( 3u )] == 2u );
            CHECK( counters._runs == 0u );
        }
    }

    TEST_CASE( "Push command merging preserves shared uniform storage", "[push_constants]" )
    {
        UniformData uniforms;
        const F32 value = 3.f;
        uniforms.set( 1u, PushConstantType::FLOAT, value );
        GFX::SendPushConstantsCommand lhs, rhs;
        lhs._uniformData = rhs._uniformData = &uniforms;
        lhs._fastData.data[0] = MAT4_IDENTITY;
        lhs._fastData.computeFlags();
        rhs._fastData.data[1] = MAT4_ZERO;
        rhs._fastData.computeFlags();
        REQUIRE( GFX::Merge( &lhs, &rhs ) );
        REQUIRE( uniforms.entries().size() == 1u );
        F32 stored = 0.f;
        std::memcpy( &stored, uniforms.data( uniforms.entries()[0]._range._startOffset ), sizeof(stored) );
        CHECK( stored == value );
    }

    TEST_CASE( "Uniform merges are transactional and later values win", "[push_constants]" )
    {
        UniformData lhs, rhs;
        const F32 oldValue = 1.f, newValue = 2.f;
        lhs.set( 1u, PushConstantType::FLOAT, oldValue );
        rhs.set( 2u, PushConstantType::FLOAT, newValue );
        rhs.set( 1u, PushConstantType::FLOAT, newValue );
        REQUIRE( Merge( lhs, rhs ) );
        CHECK( rhs.entries().empty() );
        REQUIRE( lhs.entries().size() == 2u );
        for ( const auto& entry : lhs.entries() )
        {
            F32 stored = 0.f;
            std::memcpy( &stored, lhs.data( entry._range._startOffset ), sizeof(stored) );
            CHECK( stored == newValue );
        }

        rhs.set( 3u, PushConstantType::FLOAT, oldValue );
        const std::array<F32, 2> incompatible{{oldValue, newValue}};
        rhs.set( 1u, PushConstantType::FLOAT, incompatible.data(), incompatible.size() );
        CHECK_FALSE( Merge( lhs, rhs ) );
        CHECK( lhs.entries().size() == 2u );
        CHECK( rhs.entries().size() == 2u );
        F32 stored = 0.f;
        std::memcpy( &stored, lhs.data( lhs.entries()[0]._range._startOffset ), sizeof(stored) );
        CHECK( stored == newValue );

        UniformData empty;
        REQUIRE( Merge( empty, rhs ) );
        CHECK( empty.entries().size() == 2u );
        CHECK( rhs.entries().empty() );
    }

    TEST_CASE( "Push cache replays all known slots after shader changes", "[push_constants]" )
    {
        PushConstantsStruct cache, firstShader, secondShader, update;
        update.data[0] = MAT4_IDENTITY;
        update.computeFlags();
        cache.merge( update );
        firstShader.merge( cache );

        secondShader.merge( cache );
        CHECK( secondShader.data[0] == MAT4_IDENTITY );
        CHECK( secondShader.dataFlags() == PushConstantsStruct::FIRST );

        update = {};
        update.data[1] = MAT4_ZERO;
        update.computeFlags();
        cache.merge( update );
        secondShader.merge( cache );
        CHECK( secondShader.data[0] == MAT4_IDENTITY );
        CHECK( secondShader.data[1] == MAT4_ZERO );

        firstShader.merge( cache );
        CHECK( firstShader == secondShader );
        CHECK( firstShader.dataFlags() == PushConstantsStruct::BOTH );
    }

    TEST_CASE( "Push commands coalesce compatible slots without changing conflicts", "[push_constants]" )
    {
        GFX::SendPushConstantsCommand lhs, rhs;
        lhs._fastData.data[0] = MAT4_IDENTITY;
        lhs._fastData.computeFlags();
        rhs._fastData.data[1] = MAT4_ZERO;
        rhs._fastData.computeFlags();
        REQUIRE( GFX::Merge( &lhs, &rhs ) );
        CHECK( lhs._fastData.data[0] == MAT4_IDENTITY );
        CHECK( lhs._fastData.data[1] == MAT4_ZERO );
        CHECK( lhs._fastData.dataFlags() == PushConstantsStruct::BOTH );

        rhs = {};
        rhs._fastData.data[0] = MAT4_ZERO;
        rhs._fastData.computeFlags();
        const PushConstantsStruct before = lhs._fastData;
        CHECK_FALSE( GFX::Merge( &lhs, &rhs ) );
        CHECK( lhs._fastData == before );

        rhs._fastData.data[0] = MAT4_IDENTITY;
        rhs._fastData.computeFlags();
        CHECK( GFX::Merge( &lhs, &rhs ) );
        CHECK( lhs._fastData == before );
    }

    TEST_CASE( "Partial push constants preserve previously supplied slots", "[push_constants]" )
    {
        PushConstantsStruct cached, update;
        update.data[0] = MAT4_IDENTITY;
        REQUIRE( update.computeFlags() == PushConstantsStruct::FIRST );
        cached.merge( update );
        CHECK( cached.data[0] == MAT4_IDENTITY );
        CHECK( cached.data[1] == MAT4_NEGATIVE_ONE );

        update = {};
        update.data[1] = MAT4_ZERO;
        REQUIRE( update.computeFlags() == PushConstantsStruct::SECOND );
        cached.merge( update );
        CHECK( cached.data[0] == MAT4_IDENTITY );
        CHECK( cached.data[1] == MAT4_ZERO );
        CHECK( cached.dataFlags() == PushConstantsStruct::BOTH );

        update = {};
        cached.merge( update );
        CHECK( cached.data[0] == MAT4_IDENTITY );
        CHECK( cached.data[1] == MAT4_ZERO );
        update.data[0] = MAT4_ZERO;
        update.computeFlags();
        cached.merge( update );
        CHECK( cached.data[1] == MAT4_ZERO );
        CHECK( cached.data[0] == MAT4_ZERO );
    }

    TEST_CASE( "Vulkan texture aspects follow packing, not attachment usage", "[texture_fallbacks]" )
    {
        TextureDescriptor descriptor;
        CHECK( vkTexture::GetAspectFlags( descriptor ) == VK_IMAGE_ASPECT_COLOR_BIT );
        descriptor._packing = GFXImagePacking::DEPTH;
        CHECK( vkTexture::GetAspectFlags( descriptor ) == VK_IMAGE_ASPECT_DEPTH_BIT );
        descriptor._packing = GFXImagePacking::DEPTH_STENCIL;
        CHECK( vkTexture::GetAspectFlags( descriptor ) == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) );
    }

    TEST_CASE( "Sampler reflection retains fallback compatibility traits", "[texture_fallbacks]" )
    {
        struct CompilerScope
        {
            bool _owned{ !SpirvHelper::s_isInit };
            CompilerScope() { if ( _owned ) SpirvHelper::Init(); }
            ~CompilerScope() { if ( _owned ) SpirvHelper::Finalize(); }
        } compiler;
        const char* source = R"(#version 450
layout(set = 3, binding = 0) uniform sampler2DArray sArray;
layout(set = 3, binding = 1) uniform samplerCube sCube;
layout(set = 3, binding = 2) uniform samplerCubeArray sCubeArray;
layout(set = 3, binding = 3) uniform isampler3D sInteger;
layout(set = 3, binding = 4) uniform usampler1D sUnsigned;
layout(set = 3, binding = 5) uniform sampler2DShadow sDepth;
layout(set = 3, binding = 6) uniform sampler2DMS sMSAA;
layout(location = 0) out vec4 colour;
void main() {
    colour = texture(sArray, vec3(0.5, 0.5, 0.0))
           + texture(sCube, vec3(1.0, 0.0, 0.0))
           + texture(sCubeArray, vec4(1.0, 0.0, 0.0, 0.0))
           + vec4(texture(sInteger, vec3(0.5)))
           + vec4(texture(sUnsigned, 0.5))
           + vec4(texture(sDepth, vec3(0.5)))
           + texelFetch(sMSAA, ivec2(0), 0);
}
)";
        std::vector<unsigned int> spirv;
        REQUIRE( SpirvHelper::GLSLtoSPV( ShaderType::FRAGMENT, source, spirv, RenderAPI::Vulkan ) );
        Reflection::Data data;
        REQUIRE( SpirvHelper::BuildReflectionData( ShaderType::FRAGMENT, spirv, RenderAPI::Vulkan, data ) );
        const std::array expectedTypes{
            TextureType::TEXTURE_2D_ARRAY, TextureType::TEXTURE_CUBE_MAP, TextureType::TEXTURE_CUBE_ARRAY,
            TextureType::TEXTURE_3D, TextureType::TEXTURE_1D, TextureType::TEXTURE_2D, TextureType::TEXTURE_2D
        };
        REQUIRE( data._images.size() == expectedTypes.size() );
        for ( U8 slot = 0u; slot < expectedTypes.size(); ++slot )
        {
            const auto image = std::find_if( data._images.begin(), data._images.end(), [slot](const Reflection::ImageEntry& it)
            {
                return it._bindingSlot == slot;
            } );
            REQUIRE( image != data._images.end() );
            CHECK( image->_textureType == expectedTypes[slot] );
            CHECK( image->_combinedImageSampler );
            CHECK( image->_isMultiSampled == (slot == 6u) );
            CHECK( image->_isDepth == (slot == 5u) );
            CHECK( image->_sampledDataType == (slot == 3u ? GFXDataFormat::SIGNED_INT :
                                             slot == 4u ? GFXDataFormat::UNSIGNED_INT : GFXDataFormat::UNSIGNED_BYTE) );
        }
    }

    TEST_CASE( "Default sampler textures preserve dimensionality and sample format", "[texture_fallbacks]" )
    {
        for ( U8 type = 0u; type < to_base(TextureType::COUNT); ++type )
        {
            const TextureType textureType = static_cast<TextureType>(type);
            const TextureDescriptor colour = Texture::DefaultTextureDescriptor( textureType, GFXDataFormat::UNSIGNED_BYTE, false );
            CHECK( colour._texType == textureType );
            CHECK( colour._layerCount == 1u );
            CHECK( colour._msaaSamples == 0u );
            CHECK( colour._mipMappingState == MipMappingState::OFF );
            CHECK( colour._baseFormat == GFXImageFormat::RGBA );
            CHECK( colour._packing == GFXImagePacking::NORMALIZED );
            for ( const GFXDataFormat dataType : {GFXDataFormat::SIGNED_INT, GFXDataFormat::UNSIGNED_INT} )
            {
                const TextureDescriptor integer = Texture::DefaultTextureDescriptor( textureType, dataType, false );
                CHECK( integer._texType == textureType );
                CHECK( integer._dataType == dataType );
                CHECK( integer._packing == GFXImagePacking::UNNORMALIZED );
            }
            if ( textureType != TextureType::TEXTURE_3D )
            {
                const TextureDescriptor depth = Texture::DefaultTextureDescriptor( textureType, GFXDataFormat::UNSIGNED_BYTE, true );
                CHECK( depth._texType == textureType );
                CHECK( depth._baseFormat == GFXImageFormat::RED );
                CHECK( depth._dataType == GFXDataFormat::FLOAT_32 );
                CHECK( depth._packing == GFXImagePacking::DEPTH );
            }
        }
    }

    TEST_CASE( "Texture update source layouts", "[texture_updates]" )
    {
        TextureDescriptor descriptor;
        TextureUpdateLayout layout;

        SECTION( "compact RGBA rectangle uses region size, not texture size" )
        {
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, {}, layout ) );
            CHECK( layout._rowBytes == 12u );
            CHECK( layout._rowStride == 12u );
            CHECK( layout._sourceOffset == 0u );
            CHECK( layout._stagingSize == 24u );
            CHECK( layout._requiredSize == 24u );
        }
        SECTION( "full atlas buffer uses texel row length and source skips" )
        {
            const PixelAlignment alignment{ ._rowLength = 64u, ._skipPixels = 5u, ._skipRows = 7u };
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, alignment, layout ) );
            CHECK( layout._rowStride == 256u );
            CHECK( layout._sourceOffset == 1812u );
            CHECK( layout._requiredSize == 2080u );
            CHECK( layout._stagingSize == 24u );
        }
        SECTION( "RGB row alignment rounds up instead of multiplying" )
        {
            descriptor._baseFormat = GFXImageFormat::RGB;
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, {}, layout ) );
            CHECK( layout._rowBytes == 9u );
            CHECK( layout._rowStride == 12u );
            CHECK( layout._requiredSize == 21u );
            CHECK( layout._stagingSize == 18u );
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, { ._alignment = 1u }, layout ) );
            CHECK( layout._requiredSize == 18u );
        }
        SECTION( "single-channel font atlas" )
        {
            descriptor._baseFormat = GFXImageFormat::RED;
            const PixelAlignment alignment{ ._alignment = 1u, ._rowLength = 64u, ._skipPixels = 5u, ._skipRows = 7u };
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, alignment, layout ) );
            CHECK( layout._sourceOffset == 453u );
            CHECK( layout._requiredSize == 520u );
            CHECK( layout._stagingSize == 6u );
        }
        SECTION( "multiple layers or depth slices retain source pitch" )
        {
            const PixelAlignment alignment{ ._rowLength = 8u, ._skipPixels = 1u, ._skipRows = 1u };
            REQUIRE( Texture::GetUpdateLayout( descriptor, {2u, 3u, 2u}, alignment, layout ) );
            CHECK( layout._sliceStride == 96u );
            CHECK( layout._sourceOffset == 36u );
            CHECK( layout._requiredSize == 204u );
            CHECK( layout._stagingSize == 48u );
        }
        SECTION( "packed pixels respect requested row alignment" )
        {
            descriptor._packing = GFXImagePacking::RGBA_4444;
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, { ._alignment = 1u }, layout ) );
            CHECK( layout._rowBytes == 6u );
            CHECK( layout._rowStride == 6u );
            CHECK( layout._requiredSize == 12u );
        }
        SECTION( "R11G11B10 uploads describe the shared half-float source" )
        {
            descriptor._baseFormat = GFXImageFormat::RGB;
            descriptor._dataType = GFXDataFormat::FLOAT_16;
            descriptor._packing = GFXImagePacking::RGB_111110F;
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, {}, layout ) );
            CHECK( layout._rowBytes == 18u );
            CHECK( layout._rowStride == 20u );
            CHECK( layout._requiredSize == 38u );
            CHECK( layout._stagingSize == 36u );
        }
        SECTION( "1D uploads ignore row skips like OpenGL" )
        {
            descriptor._texType = TextureType::TEXTURE_1D;
            REQUIRE( Texture::GetUpdateLayout( descriptor, {3u, 1u, 1u}, { ._rowLength = 8u, ._skipPixels = 2u, ._skipRows = 7u }, layout ) );
            CHECK( layout._sourceOffset == 8u );
            CHECK( layout._requiredSize == 20u );
        }
        SECTION( "BC blocks include incomplete edge blocks" )
        {
            descriptor._baseFormat = GFXImageFormat::BC1;
            REQUIRE( Texture::GetUpdateLayout( descriptor, {7u, 5u, 2u}, {}, layout ) );
            CHECK( layout._rowBytes == 16u );
            CHECK( layout._rowCount == 2u );
            CHECK( layout._requiredSize == 64u );
            descriptor._baseFormat = GFXImageFormat::BC3;
            REQUIRE( Texture::GetUpdateLayout( descriptor, {7u, 5u, 2u}, {}, layout ) );
            CHECK( layout._requiredSize == 128u );
            CHECK_FALSE( Texture::GetUpdateLayout( descriptor, {4u, 4u, 1u}, { ._rowLength = 8u }, layout ) );
        }
        SECTION( "invalid and overflowing pixel-store inputs are rejected" )
        {
            CHECK_FALSE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, { ._alignment = 3u }, layout ) );
            CHECK_FALSE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, { ._rowLength = 2u }, layout ) );
            CHECK_FALSE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, { ._rowLength = 4u, ._skipPixels = 2u }, layout ) );
            CHECK_FALSE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, { ._rowLength = SIZE_MAX }, layout ) );
            CHECK_FALSE( Texture::GetUpdateLayout( descriptor, {3u, 2u, 1u}, { ._skipRows = SIZE_MAX }, layout ) );
            CHECK_FALSE( Texture::GetUpdateLayout( descriptor, {0u, 2u, 1u}, {}, layout ) );
        }
    }

    TEST_CASE( "Texture update mip and layer bounds", "[texture_updates]" )
    {
        SECTION( "nonzero mip coordinates are already mip-local" )
        {
            CHECK( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D, {64u, 32u, 1u}, 1u, 7u, 2u, {13u, 6u, 0u}, {3u, 2u, 1u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D, {64u, 32u, 1u}, 1u, 7u, 2u, {14u, 6u, 0u}, {3u, 2u, 1u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D, {64u, 32u, 1u}, 1u, 7u, ALL_MIPS, {}, {1u, 1u, 1u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D, {64u, 32u, 1u}, 1u, 7u, 7u, {}, {1u, 1u, 1u} ) );
            CHECK( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D, {64u, 32u, 1u}, 1u, 7u, 6u, {}, {1u, 1u, 1u} ) );
        }
        SECTION( "array layers do not shrink with mips" )
        {
            CHECK( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D_ARRAY, {64u, 32u, 1u}, 4u, 7u, 2u, {0u, 0u, 2u}, {4u, 4u, 2u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D_ARRAY, {64u, 32u, 1u}, 4u, 7u, 2u, {0u, 0u, 3u}, {4u, 4u, 2u} ) );
        }
        SECTION( "cube z selects individual faces" )
        {
            CHECK( Texture::IsValidUpdateRegion( TextureType::TEXTURE_CUBE_ARRAY, {32u, 32u, 1u}, 2u, 6u, 1u, {0u, 0u, 11u}, {4u, 4u, 1u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_CUBE_ARRAY, {32u, 32u, 1u}, 2u, 6u, 1u, {0u, 0u, 12u}, {4u, 4u, 1u} ) );
        }
        SECTION( "3D depth shrinks with mips" )
        {
            CHECK( Texture::IsValidUpdateRegion( TextureType::TEXTURE_3D, {32u, 32u, 8u}, 1u, 6u, 1u, {0u, 0u, 2u}, {4u, 4u, 2u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_3D, {32u, 32u, 8u}, 1u, 6u, 1u, {0u, 0u, 3u}, {4u, 4u, 2u} ) );
        }
        SECTION( "1D arrays use z for layers" )
        {
            CHECK( Texture::IsValidUpdateRegion( TextureType::TEXTURE_1D_ARRAY, {32u, 1u, 1u}, 4u, 6u, 1u, {0u, 0u, 2u}, {4u, 1u, 2u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_1D_ARRAY, {32u, 1u, 1u}, 4u, 6u, 1u, {0u, 1u, 2u}, {4u, 1u, 2u} ) );
        }
        SECTION( "zero extents and wrapped coordinates are invalid" )
        {
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D, {64u, 32u, 1u}, 1u, 7u, 0u, {}, {1u, 0u, 1u} ) );
            CHECK_FALSE( Texture::IsValidUpdateRegion( TextureType::TEXTURE_2D, {64u, 32u, 1u}, 1u, 7u, 0u, {65535u, 0u, 0u}, {2u, 1u, 1u} ) );
        }
    }

    namespace Attorney
    {
        class VKAPITestAccess
        {
        public:
            static VKTransferQueue& queue() noexcept { return VK_API::s_transferQueue; }
        };
    }

    TEST_CASE("VKTransferQueue producer non-blocking and Flush drains", "[vk_transfer_queue]") {
        VKTransferQueue::TransferRequest tmp{};

        while (Attorney::VKAPITestAccess::queue()._requests.try_dequeue(tmp))
        {
        }

        Attorney::VKAPITestAccess::queue()._dirty.store(false, std::memory_order_release);

        SECTION("single enqueue is non-blocking and visible")
        {
            VKTransferQueue::TransferRequest req{};
            req.srcBuffer = VK_NULL_HANDLE;

            VK_API::RegisterTransferRequest(req);

            REQUIRE(Attorney::VKAPITestAccess::queue()._requests.try_dequeue(tmp));
        }

        SECTION("Flush drains all queued requests and clears dirty")
        {
            constexpr size_t N = 128;
            VKTransferQueue::TransferRequest req{};
            req.srcBuffer = VK_NULL_HANDLE;

            for (size_t i = 0; i < N; ++i)
            {
                VK_API::RegisterTransferRequest(req);
            }

            REQUIRE(Attorney::VKAPITestAccess::queue()._dirty.load(std::memory_order_acquire));

            // Call the consumer (simulating the render thread). VK_NULL_HANDLE is acceptable for this unit test.
            VK_API::FlushBufferTransferRequests(VK_NULL_HANDLE);

            REQUIRE(!Attorney::VKAPITestAccess::queue()._dirty.load(std::memory_order_acquire));
            REQUIRE(!Attorney::VKAPITestAccess::queue()._requests.try_dequeue(tmp));
        }
    }

    TEST_CASE( "VkBufferTransferProcessor flushes before batching overlapping destination regions", "[vk_transfer_queue][vulkan]" )
    {
        const VkBuffer srcA = std::bit_cast<VkBuffer>( static_cast<U64>( 0x100u ) );
        const VkBuffer srcB = std::bit_cast<VkBuffer>( static_cast<U64>( 0x200u ) );
        const VkBuffer dstA = std::bit_cast<VkBuffer>( static_cast<U64>( 0x300u ) );
        const VkBuffer dstB = std::bit_cast<VkBuffer>( static_cast<U64>( 0x400u ) );

        SECTION( "overlap detection handles adjacent, zero-sized, null, and near-limit ranges" )
        {
            CHECK( BufferRangesOverlap( 0u, 64u, 0u, 64u ) );
            CHECK( BufferRangesOverlap( 0u, 64u, 32u, 64u ) );
            CHECK( BufferRangesOverlap( 32u, 64u, 0u, 64u ) );
            CHECK_FALSE( BufferRangesOverlap( 0u, 64u, 64u, 64u ) );
            CHECK_FALSE( BufferRangesOverlap( 64u, 64u, 0u, 64u ) );
            CHECK_FALSE( BufferRangesOverlap( 0u, 0u, 0u, 64u ) );
            CHECK_FALSE( BufferRangesOverlap( 0u, 64u, 0u, 0u ) );
            CHECK( BufferRangesOverlap( std::numeric_limits<VkDeviceSize>::max() - 16u, 16u,
                                        std::numeric_limits<VkDeviceSize>::max() - 8u, 8u ) );
            CHECK_FALSE( BufferRangesOverlap( std::numeric_limits<VkDeviceSize>::max() - 16u, 8u,
                                              std::numeric_limits<VkDeviceSize>::max() - 8u, 8u ) );

            VKTransferQueue::TransferRequest a{ .dstOffset = 16u, .size = 64u, .srcBuffer = srcA, .dstBuffer = dstA };
            VKTransferQueue::TransferRequest b{ .dstOffset = 48u, .size = 64u, .srcBuffer = srcB, .dstBuffer = dstA };
            CHECK( TransferRequestDestinationsOverlap( a, b ) );

            b.dstBuffer = dstB;
            CHECK_FALSE( TransferRequestDestinationsOverlap( a, b ) );

            b.dstBuffer = VK_NULL_HANDLE;
            a.dstBuffer = VK_NULL_HANDLE;
            CHECK_FALSE( TransferRequestDestinationsOverlap( a, b ) );
        }

        SECTION( "disjoint copies share one batch while duplicate or overlapping writes split batches in FIFO order" )
        {
            VkBufferTransferProcessor processor;
            processor.reset();

            const VKTransferQueue::TransferRequest first{
                .srcOffset = 0u,
                .dstOffset = 0u,
                .size = 64u,
                .srcBuffer = srcA,
                .dstBuffer = dstA,
                .dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
            };
            const VKTransferQueue::TransferRequest disjoint{
                .srcOffset = 64u,
                .dstOffset = 64u,
                .size = 64u,
                .srcBuffer = srcA,
                .dstBuffer = dstA,
                .dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
            };
            processor.enqueueTransfer( first, VK_NULL_HANDLE );
            processor.enqueueTransfer( disjoint, VK_NULL_HANDLE );
            CHECK( processor._transferBatchedCount == 2u );

            const VKTransferQueue::TransferRequest duplicate{
                .srcOffset = 128u,
                .dstOffset = 0u,
                .size = 64u,
                .srcBuffer = srcA,
                .dstBuffer = dstA,
                .dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
            };
            processor.enqueueTransfer( duplicate, VK_NULL_HANDLE );
            REQUIRE( processor._transferBatchedCount == 1u );
            CHECK( processor._transferQueueBatched[0].srcOffset == 128u );
            CHECK( processor._transferQueueBatched[0].dstOffset == 0u );

            const VKTransferQueue::TransferRequest partialFromDifferentSource{
                .srcOffset = 0u,
                .dstOffset = 32u,
                .size = 64u,
                .srcBuffer = srcB,
                .dstBuffer = dstA,
                .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
            };
            processor.enqueueTransfer( partialFromDifferentSource, VK_NULL_HANDLE );
            REQUIRE( processor._transferBatchedCount == 1u );
            CHECK( processor._transferQueueBatched[0].srcBuffer == srcB );
            CHECK( processor._transferQueueBatched[0].dstOffset == 32u );
        }

        SECTION( "intermediate batch flushes include transfer write visibility for following batches" )
        {
            VkBufferTransferProcessor processor;
            processor.reset();

            const VKTransferQueue::TransferRequest req{
                .dstOffset = 0u,
                .size = 64u,
                .srcBuffer = srcA,
                .dstBuffer = dstA,
                .dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
            };

            processor.enqueueTransfer( req, VK_NULL_HANDLE );
            processor.processCurrentBatch( VK_NULL_HANDLE, true );
            REQUIRE( processor.pendingBarriers().size() == 1u );
            CHECK( ( processor.pendingBarriers()[0].dstStageMask & VK_PIPELINE_STAGE_2_TRANSFER_BIT ) != 0u );
            CHECK( ( processor.pendingBarriers()[0].dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT ) != 0u );
            processor.flushBarriers( VK_NULL_HANDLE );

            processor.enqueueTransfer( req, VK_NULL_HANDLE );
            processor.processCurrentBatch( VK_NULL_HANDLE, false );
            REQUIRE( processor.pendingBarriers().size() == 1u );
            CHECK( processor.pendingBarriers()[0].dstStageMask == VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT );
            CHECK( processor.pendingBarriers()[0].dstAccessMask == VK_ACCESS_2_UNIFORM_READ_BIT );
        }
    }
} //namespace Divide
