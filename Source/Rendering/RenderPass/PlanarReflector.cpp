// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PlanarReflector.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Rendering/Camera/Headers/Camera.h"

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

    void PlanarReflector::render( const RenderCbkParams& params,
                                  const Plane<F32>& mirrorPlane,
                                  const Settings& settings,
                                  GFX::CommandBuffer& bufferInOut,
                                  GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        DIVIDE_ASSERT( params._reflectType == ReflectorType::PLANAR );

        params._camera->updateLookAt();
        _camera->fromCamera( *params._camera );
        _camera->setReflection( mirrorPlane );

        RenderPassParams passParams = {};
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

        GFXRTPool& rtPool = params._context.renderTargetPool();
        RenderTarget* reflectTarget = rtPool.getRenderTarget( params._renderTarget );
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

        GFX::ComputeMipMapsCommand computeMipMapsCommand = {};
        computeMipMapsCommand._texture = reflectTarget->getAttachment( RTAttachmentType::COLOUR )->texture();
        computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
        GFX::EnqueueCommand( bufferInOut, computeMipMapsCommand );
    }

} // namespace Divide
