// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/WorldAOGenerator.h"
#include "Headers/ShadowMap.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"

#include "Managers/Headers/RenderPassManager.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"
#include "Platform/Video/Textures/Headers/Texture.h"

namespace Divide
{
    namespace
    {
        static_assert( Config::Lighting::WORLD_AO_DEPTH_BITS == 16u || Config::Lighting::WORLD_AO_DEPTH_BITS == 32u,
                       "World AO depth is either 16-bit unsigned normalised or 32-bit float." );
        static_assert( Config::Lighting::WORLD_AO_LEVEL_COUNT >= 2u, "World AO needs a fine and a coarse level." );

        // Casters whose bounds are smaller than this, in metres, along every axis stay out of the mask.
        constexpr F32 g_minCasterExtents = 1.75f;
        constexpr F32 g_verticalMargin = 50.f;
    }

    WorldAOGenerator::WorldAOGenerator( GFXDevice& context )
        : _context( context )
        , _camera( Camera::CreateCamera( "WorldAOCamera", Camera::Mode::STATIC ) )
    {
        // Shaders read single texels and filter the comparison themselves.
        SamplerDescriptor sampler{};
        sampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        sampler._minFilter = TextureFilter::NEAREST;
        sampler._magFilter = TextureFilter::NEAREST;
        sampler._mipSampling = TextureMipSampling::NONE;
        sampler._anisotropyLevel = 0u;

        TextureDescriptor depthDescriptor{};
        depthDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        depthDescriptor._dataType = Config::Lighting::WORLD_AO_DEPTH_BITS == 16u ? GFXDataFormat::UNSIGNED_SHORT : GFXDataFormat::FLOAT_32;
        depthDescriptor._baseFormat = GFXImageFormat::RED;
        depthDescriptor._packing = GFXImagePacking::DEPTH;
        depthDescriptor._layerCount = Config::Lighting::WORLD_AO_LEVEL_COUNT;
        depthDescriptor._mipMappingState = MipMappingState::OFF;

        RenderTargetDescriptor desc = {};
        desc._attachments =
        {
            InternalRTAttachmentDescriptor{ depthDescriptor, sampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 }
        };
        desc._resolution.set( Config::Lighting::WORLD_AO_RESOLUTION );
        desc._name = "WorldAO_DepthMap";

        _target = _context.renderTargetPool().allocateRT( desc );
    }

    WorldAOGenerator::~WorldAOGenerator()
    {
        DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( _target ) );
        Camera::DestroyCamera( _camera );
    }

    const WorldAOLevelData& WorldAOGenerator::generate( const WorldAOCacheKey& key, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        WorldAOStaleLevels stale{};
        for ( U8 level = 0u; level < Config::Lighting::WORLD_AO_LEVEL_COUNT; ++level )
        {
            const WorldAOCacheState& cache = _levels[level]._cache;
            stale[level] = cache.needsRefresh( key, _levels[level]._pendingCasters, WorldAORecenterDistance( level ) );
            if ( cache._valid && cache._key._sceneGUID != key._sceneGUID )
            {
                // A level that still holds another scene stays unused until its turn to render.
                _levelData._details[level].x = 0.f;
            }
        }

        const U8 level = WorldAONextLevel( stale, _lastRendered );
        if ( RenderSmokeTest::PerfModeRequested() && GFXDevice::FrameCount() % 64u == 0u )
        {
            Console::printfn( "[WorldAOMetrics] frame={} revision={} refresh={} level={}",
                              GFXDevice::FrameCount(), key._revision, level < Config::Lighting::WORLD_AO_LEVEL_COUNT, level );
        }
        if ( level < Config::Lighting::WORLD_AO_LEVEL_COUNT )
        {
            renderLevel( level, key, bufferInOut, memCmdInOut );
            _lastRendered = level;
        }

        return _levelData;
    }

    void WorldAOGenerator::renderLevel( const U8 level, const WorldAOCacheKey& key, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        Level& state = _levels[level];
        state._cache._key = key;
        state._cache._key._center = WorldAOSnapCenter( key._center, level );
        state._cache._valid = true;
        state._pendingCasters = false;

        const std::array<F32, 2>& center = state._cache._key._center;
        const F32 top = key._height[1] + g_verticalMargin;
        const F32 bottom = key._height[0] - g_verticalMargin;
        const float3 eye{ center[0], top, center[1] };
        const float3 target{ center[0], top - 1.f, center[1] };

        const I32 extent = to_I32( Config::Lighting::WORLD_AO_LEVEL_EXTENTS[level] );
        const Rect<I32> orthoRect = { -extent, extent, -extent, extent };
        const float2 zPlanes = { 1.f, top - bottom };

        const mat4<F32> viewMatrix = _camera->lookAt( eye, target, WORLD_Z_NEG_AXIS );
        const mat4<F32> projMatrix = _camera->setProjection( orthoRect, zPlanes );
        _camera->updateLookAt();

        RenderPassParams params = {};
        params._sourceNode = nullptr;
        params._stagePass = ShadowMap::WorldAOStagePass();
        params._target = _target._targetID;
        params._maxLoD = -1;
        params._refreshLightData = false;
        params._passName = "WorldAOPass";
        params._pendingShaderOut = &state._pendingCasters;
        params._cullFlags = ShadowMap::WorldAOCullFlags();
        params._minExtents.set( g_minCasterExtents );
        params._clearDescriptorMainPass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
        params._targetDescriptorMainPass._writeLayers[RT_DEPTH_ATTACHMENT_IDX]._layer = { level, 1u };

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "World AO Render Pass";
        _context.context().kernel().renderPassManager()->doCustomPass( _camera, params, bufferInOut, memCmdInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        const mat4<F32> viewProjection = ShadowMap::BiasedViewProjection( mat4<F32>::Multiply( projMatrix, viewMatrix ) );
        const float3 depthGradient{ viewProjection.m[0][2], viewProjection.m[1][2], viewProjection.m[2][2] };
        _levelData._viewProjection[level] = viewProjection;
        _levelData._details[level].set( WorldAOTexelSize( level ), depthGradient.length(), 0.f, 0.f );
    }
} //namespace Divide
