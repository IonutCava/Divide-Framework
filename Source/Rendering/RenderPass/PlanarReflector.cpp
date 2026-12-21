// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PlanarReflector.h"
#include "Headers/PlanarReflectionFilter.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Headers/Renderer.h"

namespace Divide
{
    PlanarReflector::PlanarReflector( const Str<256>& name )
        : _camera( Camera::CreateCamera( name, Camera::Mode::STATIC ) )
    {
    }

    PlanarReflector::~PlanarReflector()
    {
        auto ret = Camera::DestroyCamera( _camera );
        DIVIDE_UNUSED( ret );
    }

    Plane<F32> PlanarReflector::FacePlane( const float3& worldPosition,
                                           const quatf& worldOrientation,
                                           const float3& worldScale,
                                           const BoundingBox& localBounds ) noexcept
    {
        // Scale and rotation keep the local +Y face perpendicular to the rotated +Y axis, so only its height needs scaling
        const float3 normal         = Normalized( float3( worldOrientation * WORLD_Y_AXIS ) );
        const F32    distanceAlongY = Dot( normal, worldPosition ) + worldScale.y * localBounds._max.y;
        return Plane<F32>( normal, -distanceAlongY );
    }

    std::array<float3, 4> PlanarReflector::FaceCorners( const float3& worldPosition,
                                                        const quatf& worldOrientation,
                                                        const float3& worldScale,
                                                        const BoundingBox& localBounds ) noexcept
    {
        const float3& lo = localBounds._min;
        const float3& hi = localBounds._max;
        const std::array<float3, 4> localCorners
        {
            float3( lo.x, hi.y, lo.z ),
            float3( hi.x, hi.y, lo.z ),
            float3( hi.x, hi.y, hi.z ),
            float3( lo.x, hi.y, hi.z )
        };

        std::array<float3, 4> ret;
        for ( size_t i = 0u; i < ret.size(); ++i )
        {
            ret[i] = worldPosition + float3( worldOrientation * (localCorners[i] * worldScale) );
        }
        return ret;
    }

    Rect<I32> PlanarReflector::ScreenRect( const std::span<const float3> faceCorners,
                                           const mat4<F32>& viewProjection,
                                           const vec2<U16> targetSize,
                                           const vec2<I32> marginTexels ) noexcept
    {
        // Behind the eye, the projection would mirror points through it, so clip the face to clip-space w >= MIN_W first
        constexpr F32 MIN_W = 1e-4f;

        float2 ndcMin{ std::numeric_limits<F32>::max() };
        float2 ndcMax{ std::numeric_limits<F32>::lowest() };
        bool inFront = false;
        const auto include = [&ndcMin, &ndcMax, &inFront]( const F32 x, const F32 y, const F32 w ) noexcept
        {
            const float2 ndc{ x / w, y / w };
            ndcMin.set( std::min( ndcMin.x, ndc.x ), std::min( ndcMin.y, ndc.y ) );
            ndcMax.set( std::max( ndcMax.x, ndc.x ), std::max( ndcMax.y, ndc.y ) );
            inFront = true;
        };

        const size_t cornerCount = faceCorners.size();
        for ( size_t i = 0u; i < cornerCount; ++i )
        {
            const float4 a = viewProjection * float4( faceCorners[i], 1.f );
            const float4 b = viewProjection * float4( faceCorners[(i + 1u) % cornerCount], 1.f );
            if ( a.w >= MIN_W )
            {
                include( a.x, a.y, a.w );
            }
            if ( (a.w >= MIN_W) != (b.w >= MIN_W) )
            {
                // Interpolate in double precision and pin w to MIN_W: next to the w of a face thousands of units across, such as
                // water, MIN_W vanishes in single precision and the crossing would land on w = 0
                const D64 t = (to_D64( MIN_W ) - a.w) / (to_D64( b.w ) - a.w);
                include( to_F32( a.x + (to_D64( b.x ) - a.x) * t ), to_F32( a.y + (to_D64( b.y ) - a.y) * t ), MIN_W );
            }
        }

        ndcMin.set( std::max( ndcMin.x, -1.f ), std::max( ndcMin.y, -1.f ) );
        ndcMax.set( std::min( ndcMax.x, 1.f ), std::min( ndcMax.y, 1.f ) );
        if ( !inFront || ndcMin.x >= ndcMax.x || ndcMin.y >= ndcMax.y )
        {
            return { 0, 0, 0, 0 };
        }

        const I32 width = to_I32( targetSize.width );
        const I32 height = to_I32( targetSize.height );
        const I32 x0 = std::max( to_I32( std::floor( (ndcMin.x + 1.f) * 0.5f * to_F32( width ) ) ) - marginTexels.x, 0 );
        const I32 y0 = std::max( to_I32( std::floor( (ndcMin.y + 1.f) * 0.5f * to_F32( height ) ) ) - marginTexels.y, 0 );
        const I32 x1 = std::min( to_I32( std::ceil( (ndcMax.x + 1.f) * 0.5f * to_F32( width ) ) ) + marginTexels.x, width );
        const I32 y1 = std::min( to_I32( std::ceil( (ndcMax.y + 1.f) * 0.5f * to_F32( height ) ) ) + marginTexels.y, height );
        return { x0, y0, x1 - x0, y1 - y0 };
    }

    bool PlanarReflector::render( const RenderCbkParams& params,
                                  const Plane<F32>& mirrorPlane,
                                  const std::span<const float3> faceCorners,
                                  const Settings& settings,
                                  GFX::CommandBuffer& bufferInOut,
                                  GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        DIVIDE_ASSERT( params._reflectType == ReflectorType::PLANAR );

        GFXRTPool& rtPool = params._context.renderTargetPool();
        RenderTarget* reflectTarget = rtPool.getRenderTarget( params._renderTarget );
        const vec2<U16> targetSize{ reflectTarget->getWidth(), reflectTarget->getHeight() };

        // Render as far beyond the face as the surface samples away from it, plus what the blur and texture filtering read
        const I32 filterReach = to_I32( settings._blurKernelSize ) + Config::PLANAR_REFLECTION_FILTER_MARGIN;
        const vec2<I32> marginTexels
        {
            to_I32( std::ceil( settings._sampleMargin * to_F32( targetSize.width ) ) ) + filterReach,
            to_I32( std::ceil( settings._sampleMargin * to_F32( targetSize.height ) ) ) + filterReach
        };

        // A point on the mirror plane keeps its screen position in the reflected view, so the face covers the same texels in both
        params._camera->updateLookAt();
        const Rect<I32> renderArea = ScreenRect( faceCorners, Camera::FullViewProjection( params._camera->snapshot() ), targetSize, marginTexels );
        if ( renderArea.z <= 0 || renderArea.w <= 0 )
        {
            return false;
        }

        _camera->fromCamera( *params._camera );
        _camera->setReflection( mirrorPlane );

        RenderPassParams passParams = {};
        if ( renderArea != Rect<I32>{ 0, 0, to_I32( targetSize.width ), to_I32( targetSize.height ) } )
        {
            const float2 texelToNDC{ 2.f / to_F32( targetSize.width ), 2.f / to_F32( targetSize.height ) };
            _camera->setProjectionCrop( float2( to_F32( renderArea.x ), to_F32( renderArea.y ) ) * texelToNDC - 1.f,
                                        float2( to_F32( renderArea.x + renderArea.z ), to_F32( renderArea.y + renderArea.w ) ) * texelToNDC - 1.f );
            passParams._renderArea = renderArea;
        }
        SetDefaultDrawDescriptor( passParams );

        passParams._sourceNode  = params._sgn;
        passParams._target      = params._renderTarget;
        passParams._targetHIZ   = params._hizTarget;
        passParams._targetOIT   = params._oitTarget;
        passParams._minExtents  = settings._minExtents;
        passParams._stagePass   =
        {
            ._stage    = RenderStage::REFLECTION,
            ._passType = RenderPassType::COUNT,
            ._index    = params._passIndex,
            ._variant  = static_cast<RenderStagePass::VariantType>( ReflectorType::PLANAR )
        };
        passParams._clippingPlanes.set( 0, mirrorPlane );
        passParams._passName = "Reflection";
        passParams._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )] = { settings._clearColour, true };

        auto& passManager = params._context.context().kernel().renderPassManager();
        passManager->doCustomPass( _camera, passParams, bufferInOut, memCmdInOut );

        if ( settings._blurKernelSize > 0u )
        {
            RenderTargetHandle reflectionTargetHandle{ reflectTarget, params._renderTarget };
            RenderTargetHandle reflectionBlurBuffer{ rtPool.getRenderTarget( RenderTargetNames::REFLECT::UTILS.BLUR ), RenderTargetNames::REFLECT::UTILS.BLUR };

            params._context.blurTarget( reflectionTargetHandle,          //blurSource
                                        reflectionBlurBuffer,            //blurBuffer
                                        reflectionTargetHandle,          //blurTarget
                                        RTAttachmentType::COLOUR,        //att
                                        RTColourAttachmentSlot::SLOT_0,  //slot
                                        settings._blurKernelSize,        //kernelSize
                                        settings._gaussianBlur,          //gaussian
                                        bufferInOut );                   //bufferInOut
        }

        if ( settings._filterRoughness )
        {
            const PlanarReflectionFilter::Params filterParams
            {
                ._capture      = reflectTarget,
                ._snapshot     = &params._camera->snapshot(),
                ._renderArea   = renderArea,
                ._planeNormal  = mirrorPlane._normal,
                ._borderTexels = to_I32( settings._blurKernelSize ),
                ._slot         = params._passIndex
            };
            params._context.getRenderer().planarReflectionFilter().apply( filterParams, bufferInOut );
        }

        return true;
    }

} // namespace Divide
