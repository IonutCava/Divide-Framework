// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/LightPool.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/ParallelSort.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/Lighting/Headers/LightUploadState.h"
#include "Rendering/Lighting/Headers/SpotLightGeometry.h"
#include "Rendering/Lighting/Headers/VolumetricScattering.h"

#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"

#include <bit>
#include "Utility/Headers/Localization.h"

namespace Divide
{
    LightPool::ViewLightData::ViewLightData() = default;
    LightPool::ViewLightData::~ViewLightData() = default;
    LightPool::ViewLightData::ViewLightData(ViewLightData&&) noexcept = default;
    LightPool::ViewLightData& LightPool::ViewLightData::operator=(ViewLightData&&) noexcept = default;

    Handle<Texture>       LightPool::s_lightIconsTexture = INVALID_HANDLE<Texture>;
    Handle<ShaderProgram> LightPool::s_lightImpostorShader = INVALID_HANDLE<ShaderProgram>;
    ShaderBuffer_uptr LightPool::s_shadowBuffer = nullptr;
    bool LightPool::s_hasVolumetricScatterCandidate = false;

    namespace
    {
        /// The cascades a moved dynamic caster now reaches, judged against the views they were last drawn from.
        /// A cascade whose view moves this frame is redrawn for that reason anyway.
        [[nodiscard]] U32 DynamicCascadesReachedBy( const DirectionalLightComponent& light, const BoundingSphere& caster, const CasterSizeCull sizeCull ) noexcept
        {
            const U8 cascadeCount = std::min( light.csmSplitCount(), Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT );
            std::array<F32, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> splitEnds{};
            for ( U8 i = 0u; i < cascadeCount; ++i )
            {
                splitEnds[i] = light.getShadowFloatValues( i );
            }
            return ShadowMap::CascadesReachedBy( { light.getShadowProperties()._lightVP.data(), cascadeCount }, { splitEnds.data(), cascadeCount }, caster, sizeCull );
        }

        /// intensity: the light's contribution after scene modulation (LightPool::contribution).
        [[nodiscard]] float4 ScatteringForLight( const Light& light, const F32 intensity ) noexcept
        {
            const auto scattering = [intensity]( const auto& source )
            {
                return VolumetricScattering::LightScattering( source.volumetricScattering(), source.getDiffuseColour(),
                                                             intensity, source.volumetricIntensity() );
            };
            switch ( light.getLightType() )
            {
                case LightType::DIRECTIONAL: return scattering( static_cast<const DirectionalLightComponent&>( light ) );
                case LightType::SPOT: return scattering( static_cast<const SpotLightComponent&>( light ) );
                default: return VECTOR4_ZERO;
            }
        }

        /// A light removed during play stays in the pool until the simulation resets.
        [[nodiscard]] bool IsRemoved( const Light& light )
        {
            return light.sgn() != nullptr && light.sgn()->simulationRemoved();
        }

        void ReleaseShadowSlots( Light& light, const U8 firstView )
        {
            if ( light.hasShadowArrayOffset( firstView ) )
            {
                ShadowMap::freeShadowMapOffset( light, firstView );
                light.clearShadowArrayOffsets( firstView );
            }
            if ( light.getLightType() == LightType::DIRECTIONAL )
            {
                static_cast<DirectionalLightComponent&>( light ).forgetCasterBounds( firstView );
            }
        }

        FORCE_INLINE I32 GetMaxLights( const LightType type ) noexcept
        {
            switch ( type )
            {
                case LightType::DIRECTIONAL: return to_I32( Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS );
                case LightType::POINT: return to_I32( Config::Lighting::MAX_SHADOW_CASTING_POINT_LIGHTS );
                case LightType::SPOT: return to_I32( Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS );
                default:
                case LightType::COUNT: break;
            }

            return 0;
        }
    }

    bool LightPool::IsLightInViewFrustum( const Frustum& frustum, const Light* const light ) noexcept
    {
        I8 frustumPlaneCache = -1;
        return frustum.ContainsSphere( light->boundingVolume(), frustumPlaneCache ) != FrustumCollision::FRUSTUM_OUT;
    }

    void LightPool::InitStaticData( PlatformContext& context )
    {
        ShaderBufferDescriptor bufferDescriptor = {};
        bufferDescriptor._ringBufferLength = (Config::MAX_FRAMES_IN_FLIGHT + 1u) * Config::MAX_LOCAL_PLAYER_COUNT;
        bufferDescriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
        bufferDescriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;

        {
            // Holds info about the currently active shadow casting lights:
            // ViewProjection Matrices, View Space Position, etc
            bufferDescriptor._name = "LIGHT_SHADOW";
            bufferDescriptor._elementCount = 1;
            bufferDescriptor._elementSize = sizeof( ShadowProperties );
            s_shadowBuffer = context.gfx().newShaderBuffer( bufferDescriptor );
        }
        ShaderModuleDescriptor vertModule = {};
        vertModule._moduleType = ShaderType::VERTEX;
        vertModule._sourceFile = "lightImpostorShader.glsl";

        ShaderModuleDescriptor geomModule = {};
        geomModule._moduleType = ShaderType::GEOMETRY;
        geomModule._sourceFile = "lightImpostorShader.glsl";

        ShaderModuleDescriptor fragModule = {};
        fragModule._moduleType = ShaderType::FRAGMENT;
        fragModule._sourceFile = "lightImpostorShader.glsl";

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back( vertModule );
        shaderDescriptor._modules.push_back( geomModule );
        shaderDescriptor._modules.push_back( fragModule );

        std::atomic_uint loadingTasks = 0u;
        ResourceDescriptor<ShaderProgram> lightImpostorShader( "lightImpostorShader", shaderDescriptor );
        lightImpostorShader.waitForReady( false );
        s_lightImpostorShader = CreateResource( lightImpostorShader, loadingTasks );

        ResourceDescriptor<Texture> iconImage( "LightIconTexture" );
        iconImage.assetLocation( Paths::g_imagesLocation );
        iconImage.assetName( "lightIcons.png" );
        iconImage.waitForReady( false );
        TextureDescriptor& iconDescriptor = iconImage._propertyDescriptor;
        iconDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        iconDescriptor._packing = GFXImagePacking::NORMALIZED_SRGB;

        s_lightIconsTexture = CreateResource( iconImage, loadingTasks );

        WAIT_FOR_CONDITION( loadingTasks.load() == 0u );
    }

    void LightPool::DestroyStaticData()
    {
        DestroyResource( s_lightImpostorShader );
        DestroyResource( s_lightIconsTexture );

        s_shadowBuffer.reset();
    }

    LightPool::LightPool( PlatformContext& context )
        : FrameListener( "LightPool", context.kernel().frameListenerMgr(), 231 )
        , PlatformContextComponent( context )
        , _shadowPassTimer( Time::ADD_TIMER( "Shadow Pass Timer" ) )
    {
        for ( U8 i = 0u; i < to_U8( RenderStage::COUNT ); ++i )
        {
            _activeLightCount[i].fill( 0 );
            _sortedLights[i].reserve( Config::Lighting::MAX_ACTIVE_LIGHTS_PER_FRAME );
            ViewLightDataList& views = _viewLightData[i];
            views.resize( TotalPassCountForStage( static_cast<RenderStage>( i ) ) );
            for ( ViewLightData& view : views )
            {
                view._properties.reserve( 32u );
                view._lights.reserve( 32u );
            }
        }

        _lightTypeState.fill( true );
    }

    LightPool::~LightPool()
    {
        Time::ProfileTimer::removeTimer( _shadowPassTimer );
        ShadowMap::reset();

        LockGuard<SharedMutex> w_lock( _lightLock );
        setDebugLightLocked( nullptr );
        for ( const LightList& lightList : _lights )
        {
            if ( !lightList.empty() )
            {
                Console::errorfn( LOCALE_STR( "ERROR_LIGHT_POOL_LIGHT_LEAKED" ) );
            }
        }
    }


    bool LightPool::clear() noexcept
    {
        return _lights.empty();
    }

    bool LightPool::frameStarted( [[maybe_unused]] const FrameEvent& evt )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        return true;
    }

    bool LightPool::frameEnded( [[maybe_unused]] const FrameEvent& evt )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        LockGuard<SharedMutex> w_lock( _movedSceneVolumesLock );
        FinishShadowMovementFrame( _shadowMovementBatch, _movedSceneVolumes, _interpolatingCasters );
        return true;
    }

    bool LightPool::addLight( Light& light )
    {
        const LightType type = light.getLightType();
        const U32 lightTypeIdx = to_base( type );

        LockGuard<SharedMutex> r_lock( _lightLock );
        if ( findLightLocked( light.getGUID(), type ) != end( _lights[lightTypeIdx] ) )
        {

            Console::errorfn( LOCALE_STR( "ERROR_LIGHT_POOL_DUPLICATE" ),
                             light.getGUID() );
            return false;
        }

        _lights[lightTypeIdx].emplace_back( &light );
        _totalLightCount += 1u;

        return true;
    }

    // try to remove any leftover lights
    bool LightPool::removeLight( const Light& light )
    {
        LockGuard<SharedMutex> lock( _lightLock );
        const LightList::const_iterator it = findLightLocked( light.getGUID(), light.getLightType() );

        if ( it == end( _lights[to_U32( light.getLightType() )] ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_LIGHT_POOL_REMOVE_LIGHT" ),
                             light.getGUID() );
            return false;
        }

        if ( _debugLight == &light )
        {
            setDebugLightLocked( nullptr );
        }
        ShadowMap::freeShadowMapOffset( light );
        _lights[to_U32( light.getLightType() )].erase( it );
        _totalLightCount -= 1u;
        return true;
    }

    void LightPool::onVolumeMoved( const BoundingSphere& volume, const bool staticSource, const CasterSizeCull sizeCull )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        LockGuard<SharedMutex> w_lock( _movedSceneVolumesLock );
        _movedSceneVolumes.push_back( { volume, staticSource, sizeCull } );
    }

    void LightPool::onVolumesMoved( const std::span<const MovedShadowCaster> casters )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( casters.empty() )
        {
            return;
        }

        LockGuard<SharedMutex> w_lock( _movedSceneVolumesLock );
        AppendMovedShadowCasters( _movedSceneVolumes, _interpolatingCasters, casters );
    }

    void LightPool::onSimulationTick()
    {
        LockGuard<SharedMutex> w_lock( _movedSceneVolumesLock );
        _interpolatingCasters.simulationTick();
    }

    void LightPool::onVolumeChanged( const BoundingSphere& previous, const bool previousStatic,
                                     const BoundingSphere& current, const bool currentStatic, const CasterSizeCull sizeCull )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        LockGuard<SharedMutex> w_lock( _movedSceneVolumesLock );
        AppendShadowVolumeChange( _movedSceneVolumes, previous, previousStatic, current, currentStatic, sizeCull );
    }

    void LightPool::invalidateShadowLayers(const BoundingSphere& volume, const U32 layerMask, const LightType lightType,
                                           const std::optional<BoundingSphere>& influenceBounds)
    {
        DIVIDE_ASSERT(layerMask != 0u);
        LockGuard<SharedMutex> w_lock(_movedSceneVolumesLock);
        _movedSceneVolumes.push_back({ ._volume = volume, ._layerMask = layerMask, ._lightType = lightType, ._influenceBounds = influenceBounds });
    }

    //ToDo: Generate shadow maps in parallel - Ionut
    void LightPool::generateShadowMaps( const PlayerIndex playerPass, const Camera& playerCamera, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Time::ScopedTimer timer( _shadowPassTimer );

        ShadowPassSlots<to_base( LightType::COUNT )> slots( Config::Lighting::MAX_SHADOW_CASTING_LIGHTS );

        ShadowMap::resetShadowMaps( );

        const Frustum& camFrustum = playerCamera.getFrustum();
        const CameraSnapshot& camera = playerCamera.snapshot();
        const auto& shadowSettings = _context.config().rendering.shadowMapping;
        const auto& filter = _context.config().debug.renderFilter;
        const U32 renderMask = (filter.primitives ? toBit(0) : 0u) |
                               (filter.meshes ? toBit(1) : 0u) |
                               (filter.terrain ? toBit(2) : 0u) |
                               (_lightingFrame._renderGeometry ? toBit(3) : 0u) |
                               (_lightingFrame._renderWireframe ? toBit(4) : 0u) |
                               (filter.vegetation ? toBit(5) : 0u) |
                               (filter.water ? toBit(6) : 0u) |
                               (filter.sky ? toBit(7) : 0u) |
                               (filter.particles ? toBit(8) : 0u) |
                               (filter.grassInstances ? toBit(9) : 0u) |
                               (filter.treeInstances ? toBit(10) : 0u) |
                               (shadowSettings.csm.softShadows ? toBit(11) : 0u); // The blur stores different caster depths
        const auto& visibilityDistances = _lightingFrame._visibilityDistances;
        const std::array<U8, 3> sampleCounts{shadowSettings.csm.MSAASamples, shadowSettings.point.MSAASamples,
                                           shadowSettings.spot.MSAASamples};
        const bool visibilityChanged = !ShadowValuesEqual( _shadowVisibilityDistances, visibilityDistances, SHADOW_DISTANCE_TOLERANCE );
        // Terrain shadow casters tessellate at the player view's pixel scale (dvd_tessEye.w in Terrain::prepareRender), which
        // follows the rendering width and the field of view. It is kept per player so local players with different fields of
        // view do not invalidate each other's passes every frame.
        const F32 tessPixelScale = camera._projectionMatrix.m[0][0] * to_F32( _context.gfx().renderingResolution().width );
        F32& playerTessPixelScale = _shadowTessPixelScales[playerPass];
        const bool tessScaleChanged = !COMPARE_TOLERANCE( playerTessPixelScale, tessPixelScale, SHADOW_DISTANCE_TOLERANCE );
        // These apply to every player's view; the tessellation scale only to this player's.
        const bool renderPolicyChanged = _shadowRenderMask != renderMask || visibilityChanged || _shadowSampleCounts != sampleCounts;
        _shadowRenderMask = renderMask;
        _shadowSampleCounts = sampleCounts;
        if ( tessScaleChanged )
        {
            playerTessPixelScale = tessPixelScale;
        }
        // Stored only on change so slow drift below the tolerance still accumulates into a detected change.
        if ( visibilityChanged )
        {
            _shadowVisibilityDistances = visibilityDistances;
        }
        const std::array<F32, 3> rangeCameraEye{camera._eye.x, camera._eye.y, camera._eye.z};
        const bool rangeCameraMoved = !ShadowValuesEqual( _shadowRangeCameraEye, rangeCameraEye, SHADOW_POSITION_TOLERANCE );
        if ( rangeCameraMoved )
        {
            _shadowRangeCameraEye = rangeCameraEye;
        }
        const bool cameraChanged = _directionalShadowCameras[playerPass].update(
            camera._viewMatrix, camera._projectionMatrix, camera._zPlanes.x, camera._zPlanes.y );

        constexpr U8 stageIndex = to_U8( RenderStage::SHADOW );
        LightList& sortedLights = _sortedLights[stageIndex];

        ShadowMovementBatch::Snapshot movementSnapshot{};
        {
            LockGuard<SharedMutex> lock( _movedSceneVolumesLock );
            movementSnapshot = _shadowMovementBatch.begin( _movedSceneVolumes.size() );
        }

        // Spot slots left unused this frame keep stale matrices, so the volumetric march must see them as non-scattering.
        _shadowBufferData.resetSpotScattering();
        U32 spotScatterLightCount = 0u;
        DirectionalShadowSources directionalShadows{};

        for ( Light* light : sortedLights )
        {
            light->shadowPropertyIndex( -1 );
            light->shadowView( light->getLightType() == LightType::DIRECTIONAL ? to_U8( playerPass ) : 0u );
            if ( movementSnapshot._invalidateAll || renderPolicyChanged )
            {
                light->invalidateShadows();
            }
            else if ( tessScaleChanged )
            {
                light->staticShadowsDirty( true );
                light->dynamicShadowsDirty( true );
            }
            else if ( rangeCameraMoved && light->getLightType() == LightType::SPOT )
            {
                // The static cache key decides whether the camera move invalidates the static base.
                light->dynamicShadowsDirty( true );
            }
            else if ( cameraChanged && light->getLightType() == LightType::DIRECTIONAL )
            {
                // Cascades snap to a grid. Only those the move pushed onto a new cell are redrawn.
                light->shadowViewDirty( true );
            }
        }

        struct ShadowRefresh
        {
            Light*                _light  = nullptr;
            U32                   _layers = 0u;
            ShadowRefreshFeedback _feedback{};
        };
        std::array<ShadowRefresh, Config::Lighting::MAX_SHADOW_CASTING_LIGHTS> refreshes{};
        size_t refreshCount = 0u;
        RenderPassManager& passManager = *_context.kernel().renderPassManager();
        passManager.beginViewBatch( RenderStage::SHADOW, playerPass, bufferInOut );

        for ( Light* light : sortedLights )
        {
            const LightType lType = light->getLightType();

            const LightContribution output = contribution( *light );
            if ( !light->enabled() || !light->castsShadows() || !output._visible )
            {
                ReleaseShadowSlots( *light, 0u );
                continue;
            }

            // Remember scene changes even for lights that are not selected this frame.
            const bool cacheInvalidated = isShadowCacheInvalidated( light, movementSnapshot._count );
            const U32 typeIndex = to_U32( lType );
            const U32 typeLimit = to_U32( GetMaxLights( lType ) );
            const bool shadowTypeEnabled = lType == LightType::DIRECTIONAL ? shadowSettings.csm.enabled :
                                           lType == LightType::POINT ? shadowSettings.point.enabled :
                                           lType == LightType::SPOT && shadowSettings.spot.enabled;
            if ( !_lightTypeState[typeIndex] || !shadowTypeEnabled || light->range() <= 0.f ||
                 !slots.hasCapacity( typeIndex, typeLimit ) || !IsLightInViewFrustum( camFrustum, light ) )
            {
                continue;
            }

            const bool cacheValid = ShadowMap::tryReuseShadowMaps( *light );
            const U8 layerCount = to_U8(ShadowMap::getLightLayerRequirements(*light));
            const ShadowRefreshPlan refreshPlan = BuildShadowRefreshPlan( layerCount,                        //layerCount
                                                                          light->shadowLayersDirty(),        //dirtyLayers
                                                                          cacheValid,                        //cacheValid
                                                                          light->staticShadowsDirty(),       //staticDirty
                                                                          light->dynamicShadowsDirty(),      //dynamicDirty
                                                                          light->pendingShadowCascades(),    //pendingCascades
                                                                          light->dynamicShadowLayersDirty(), //dynamicLayers
                                                                          light->shadowViewDirty(),          //viewDirty
                                                                          playerPass );                      //player
            const U32 updateMask = refreshPlan.updateMask();
            const bool reuseCached = refreshPlan.candidateMask() == 0u;
            if ( RenderSmokeTest::PerfModeRequested() && GFXDevice::FrameCount() % 64u == 0u )
            {
                Console::printfn( "[ShadowMetrics] frame={} type={} light={} name={} layers={} mask={} cacheValid={} fullInvalidation={} cameraChanged={} movedVolumes={} staticMask={} dynamicMask={}",
                                  GFXDevice::FrameCount(), TypeUtil::LightTypeToString( lType ), light->getShadowArrayOffset(),
                                  light->sgn()->name().c_str(), layerCount, updateMask, cacheValid, cacheInvalidated,
                                  cameraChanged, movementSnapshot._count, refreshPlan._staticMask, refreshPlan._dynamicMask );
            }
            ShadowRefresh& refresh = refreshes[refreshCount];
            refresh._feedback = {};
            refresh._layers   = 0u;
            if ( !reuseCached && !ShadowMap::generateShadowMaps( playerCamera,       //playerCamera
                                                                 *light,             //light
                                                                 refresh._feedback,  //feedbackOut
                                                                 bufferInOut,        //bufferInOut
                                                                 memCmdInOut,        //memCmdInOut
                                                                 refreshPlan,        //refreshPlan
                                                                 refresh._layers ) ) //refreshedLayersOut
            {
                continue;
            }
            const I32 shadowIndex = slots.reserve( typeIndex, typeLimit );
            DIVIDE_ASSERT( shadowIndex >= 0 );
            light->shadowPropertyIndex( shadowIndex );

            const Light::ShadowProperties& propsSource = light->getShadowProperties();
            switch ( lType )
            {
                case LightType::POINT:
                {
                    PointShadowProperties& propsTarget = _shadowBufferData._pointLights[shadowIndex];
                    propsTarget._details = propsSource._lightDetails;
                    const auto& point = static_cast<const PointLightComponent&>(*light);
                    const F32 radius = point.rectangle().active() ? point.rectangle().shadowRadius() : point.shadowSourceRadius();
                    propsTarget._details.x = shadowSettings.localSoftShadows ? std::max(0.f, radius) : 0.f;
                    propsTarget._position = propsSource._lightPosition[0];
                } break;
                case LightType::SPOT:
                {
                    SpotShadowProperties& propsTarget = _shadowBufferData._spotLights[shadowIndex];
                    propsTarget._details = propsSource._lightDetails;
                    propsTarget._vpMatrix = propsSource._lightVP[0];
                    propsTarget._details.x = shadowSettings.localSoftShadows ? std::max(0.f, light->shadowSourceRadius()) : 0.f;
                    propsTarget._position = propsSource._lightPosition[0];
                    const auto& spot = static_cast<const SpotLightComponent&>(*light);
                    propsTarget._scattering = ScatteringForLight( spot, output._intensity );
                    if ( propsTarget._scattering.w > 0.f )
                    {
                        const F32 cosOuter = std::cos( Angle::to_RADIANS( spot.outerConeCutoffAngle() ) );
                        const F32 slantHeight = spot.coneSlantHeight();
                        const SpotBoundingSphere bounds = SpotConeBoundingSphere( slantHeight, cosOuter );
                        propsTarget._scattering.w = SQUARED( bounds._radius );
                        propsTarget._direction = { spot.directionCache(), std::cos( Angle::to_RADIANS( spot.coneCutoffAngle() ) ) };
                        propsTarget._cone = { cosOuter, spot.range(), slantHeight, bounds._offset };
                        static_assert( Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS <= 32u );
                        _shadowBufferData._scatteringSpotMask |= 1u << shadowIndex;
                        ++spotScatterLightCount;
                    }
                } break;
                case LightType::DIRECTIONAL:
                {
                    directionalShadows[shadowIndex] =
                    {
                        ._light          = static_cast<const DirectionalLightComponent*>( light ),
                        ._intensity      = output._intensity,
                        ._shadedByClouds = light->getGUID() == _lightingFrame._modulatedLightGUID
                    };
                } break;

                case LightType::COUNT:
                default:
                    DIVIDE_UNEXPECTED_CALL();
            }

            if ( !reuseCached )
            {
                refresh._light = light;
                ++refreshCount;
            }
            // A view-only request can end with no layer redrawn.
            if ( refresh._layers != 0u )
            {
                GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Shadow Mip Chain";
                GFX::ComputeMipMapsCommand computeMipMapsCommand = {};
                computeMipMapsCommand._texture = ShadowMap::getShadowMap( lType )._rt->getAttachment( RTAttachmentType::COLOUR )->texture();
                computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
                ForEachShadowLayerRange(refresh._layers, layerCount, [&](const U8 first, const U8 count)
                {
                    computeMipMapsCommand._layerRange = {to_U16(light->getShadowArrayOffset() + first), count};
                    GFX::EnqueueCommand(bufferInOut, computeMipMapsCommand);
                });
                GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
            }
        }

        const WorldAOCacheKey worldAOKey
        {
            ._sceneGUID = _lightingFrame._sceneGUID,
            ._revision = _lightingFrame._worldAORevision,
            ._center = {camera._eye.x, camera._eye.z},
            ._height = _lightingFrame._staticHeightRange,
            ._ceiling = _lightingFrame._worldAOCeiling,
            ._renderMask = renderMask
        };
        _shadowBufferData._worldAO = ShadowMap::generateWorldAO( playerPass, worldAOKey, bufferInOut, memCmdInOut );
        passManager.finishViewBatch( RenderStage::SHADOW, memCmdInOut );
        ShadowMap::finishShadowMaps();
        for ( size_t i = 0u; i < refreshCount; ++i )
        {
            ShadowRefresh& refresh = refreshes[i];
            refresh._light->cleanShadowProperties();
            refresh._light->pendingShadowCascades( refresh._feedback.pendingCascadeMask() );
            refresh._light->dynamicShadowLayers( ShadowDynamicLayersAfterRefresh( refresh._light->dynamicShadowLayers(), refresh._layers, refresh._feedback.dynamicCascadeMask() ) );
            if ( refresh._feedback._hasPendingCasters )
            {
                refresh._light->dynamicShadowsDirty( true );
            }
        }

        const U32 directionalScatterLightCount = ShadowMap::writeDirectionalShadows( _context.config(), directionalShadows, _shadowBufferData._dirLights );
        VolumetricScattering::GetCounters().lightCount.store( directionalScatterLightCount + spotScatterLightCount, std::memory_order_relaxed );
        _shadowBufferData._cameraViewDepthRow = camera._viewMatrix.getCol( 2 );
        memCmdInOut._bufferLocks.push_back( s_shadowBuffer->writeData( _shadowBufferData.data() ) );

        _shadowBufferDirty = true;

        ShadowMap::bindShadowMaps( playerPass, bufferInOut );
    }

    void LightPool::debugLight( Light* light )
    {
        I64 lightGUID = -1;
        LightType lightType = LightType::COUNT;
        if ( light != nullptr )
        {
            SharedLock<SharedMutex> lock( _lightLock );
            for ( const LightList& lights : _lights )
            {
                const auto it = eastl::find( lights.cbegin(), lights.cend(), light );
                if ( it != lights.cend() )
                {
                    lightGUID = light->getGUID();
                    lightType = light->getLightType();
                    break;
                }
            }
            if ( lightType == LightType::COUNT )
            {
                Console::errorfn( LOCALE_STR( "ERROR_LIGHT_SHADOW_PREVIEW_CANNOT_SELECT_LIGHT_OUTSIDE" ) );
                return;
            }
        }

        if ( light != nullptr && !ShadowMap::prepareDebugViewShader( lightType ) )
        {
            return;
        }

        LockGuard<SharedMutex> lock( _lightLock );
        if ( light != nullptr )
        {
            const auto it = findLightLocked( lightGUID, lightType );
            if ( it == _lights[to_base( lightType )].cend() || *it != light )
            {
                Console::errorfn( LOCALE_STR( "ERROR_LIGHT_SHADOW_PREVIEW_SELECTED_LIGHT_REMOVED_BEFORE" ) );
                return;
            }
        }
        setDebugLightLocked( light );
    }

    Light* LightPool::debugLight() const noexcept
    {
        SharedLock<SharedMutex> lock( _lightLock );
        return _debugLight;
    }

    void LightPool::setDebugLightLocked( Light* light )
    {
        if ( light == nullptr )
        {
            ShadowMap::clearDebugViewLight( context().gfx(), _debugLight );
        }
        else
        {
            ShadowMap::setDebugViewLight( context().gfx(), light );
        }
        _debugLight = light;
    }

    LightPool::ViewLightData& LightPool::AcquireViewLightData( ViewLightDataList& views, size_t& usedCount )
    {
        if ( usedCount >= views.size() )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "View light snapshots exceed their configured stage capacity" );
        }
        return views[usedCount++];
    }

    const Light* LightPool::screenSpaceShadowLight() const
    {
        SharedLock<SharedMutex> r_lock( _lightLock );
        return FindScreenSpaceShadowLight( _lights[to_U32( LightType::DIRECTIONAL )],
                                           lightTypeEnabled( LightType::DIRECTIONAL ),
                                           [this]( const Light& light ) { return IsRemoved( light ) ? LightContribution{} : contribution( light ); } );
    }

    bool LightPool::screenSpaceShadowDirection( float3& directionToLightOut ) const
    {
        const Light* light = screenSpaceShadowLight();
        if ( light == nullptr )
        {
            return false;
        }
        directionToLightOut = Normalized( light->directionCache() * -1.f );
        return true;
    }

    U32 LightPool::LightBufferCapacity( const size_t lightCount ) noexcept
    {
        const U32 required = to_U32( std::min( lightCount, size_t{ Config::Lighting::MAX_ACTIVE_LIGHTS_PER_FRAME } ) );
        return nextPOW2( std::max( 32u, required ) );
    }

    bool LightPool::isLit( const Light& light ) const noexcept
    {
        return lightTypeEnabled( light.getLightType() ) && light.enabled() && light.range() > 0.f && !IsRemoved( light );
    }

    U32 LightPool::uploadLightList( const RenderStage stage, const LightList& lights, const mat4<F32>& viewMatrix, ViewLightData& view )
    {
        const U8 stageIndex = to_U8( stage );
        U32 ret = 0u;

        auto& lightCount = _activeLightCount[stageIndex];
        view._properties.clear();
        view._lights.clear();
        const size_t capacity = std::min( lights.size(), size_t{ Config::Lighting::MAX_ACTIVE_LIGHTS_PER_FRAME } );
        view._properties.reserve( capacity );
        view._lights.reserve( capacity );

        SpotLightComponent* spot = nullptr;
        const Light* const screenSpaceShadowSource = screenSpaceShadowLight();

        lightCount.fill( 0 );
        FColour3 tempColour;
        for ( Light* light : lights )
        {
            const LightType type = light->getLightType();
            const U32 typeIndex = to_U32( type );

            if ( isLit( *light ) )
            {
                const bool isDir = type == LightType::DIRECTIONAL;
                const LightContribution output = contribution( *light );
                if ( !output._visible )
                {
                    continue;
                }

                if ( !TryReserveLightUploadSlot( ret, Config::Lighting::MAX_ACTIVE_LIGHTS_PER_FRAME ) )
                {
                    break;
                }

                const bool isOmni = type == LightType::POINT;
                const bool isSpot = type == LightType::SPOT;
                if ( isSpot )
                {
                    spot = static_cast<SpotLightComponent*>(light);
                }

                LightProperties& temp = view._properties.emplace_back();
                view._lights.push_back( light );
                light->getDiffuseColour( tempColour );
                temp._diffuse.set( tempColour * output._intensity, isSpot ? std::cos( Angle::to_RADIANS( spot->outerConeCutoffAngle() ) ) : 0.f );
                // Omni and spot lights have a position. Directional lights have this set to (0,0,0)
                temp._position.set( isDir ? VECTOR3_ZERO : (viewMatrix * float4( light->positionCache(), 1.0f )).xyz, light->range() );
                temp._direction.set( isOmni ? VECTOR3_ZERO : (viewMatrix * float4( light->directionCache(), 0.0f )).xyz, isSpot ? std::cos( Angle::to_RADIANS( spot->coneCutoffAngle() ) ) : 0.f );
                // The shadow slot (y) is assigned by the shadow pass, which may still be recording: see patchShadowIndices.
                // The clouds shade the light the sky modulates.
                const I32 shadedByClouds = isDir && light->getGUID() == _lightingFrame._modulatedLightGUID ? 1 : 0;
                temp._options.xyz = { typeIndex, -1,
                                      isSpot ? std::bit_cast<I32>( spot->coneSlantHeight() ) : shadedByClouds };

                if ( isDir )
                {
                    temp._options.w = light == screenSpaceShadowSource ? 1 : 0;
                }
                else if ( isOmni )
                {
                    const auto& point = static_cast<const PointLightComponent&>(*light);
                    if ( point.rectangle().active() )
                    {
                        const float2 halfSize = point.rectangle()._size * 0.5f;
                        const float3 right = (viewMatrix * float4( point.emitterRight(), 0.f )).xyz;
                        temp._diffuse.set( tempColour * point.rectangle()._radiance, halfSize.x );
                        temp._direction.set( (viewMatrix * float4( point.emitterNormal(), 0.f )).xyz, halfSize.y );
                        temp._options.z = std::bit_cast<I32>( Util::PACK_HALF2x16( right.x, right.y ) );
                        temp._options.w = std::bit_cast<I32>( right.z );
                    }
                }
                ++lightCount[typeIndex];
            }
        }

        return ret;
    }

    // This should be called in a separate thread for each RenderStage
    void LightPool::sortLightData( const RenderStage stage, const CameraSnapshot& cameraSnapshot )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const U8 stageIndex = to_U8( stage );

        LightList& sortedLights = _sortedLights[stageIndex];
        sortedLights.resize( 0 );
        {
            SharedLock<SharedMutex> r_lock( _lightLock );
            sortedLights.reserve( _totalLightCount );
            for ( U8 i = 1; i < to_base( LightType::COUNT ); ++i )
            {
                sortedLights.insert( cend( sortedLights ), cbegin( _lights[i] ), cend( _lights[i] ) );
            }
        }

        const float3& eyePos = cameraSnapshot._eye;
        const auto lightSortCbk = [&eyePos]( Light* a, Light* b ) noexcept
        {
            return  a->getLightType() < b->getLightType() ||
                   (a->getLightType() == b->getLightType() &&
                    a->distanceSquared( eyePos ) < b->distanceSquared( eyePos ));
        };

        PROFILE_SCOPE( "LightPool::SortLights", Profiler::Category::Scene );
        LightList& scratch = _sortScratch[stageIndex];
        if ( scratch.size() < sortedLights.size() )
        {
            scratch.resize( sortedLights.size() );
        }
        const ParallelSortDescriptor sortDescriptor
        {
            ._parallelThreshold = Config::Lighting::PARALLEL_SORT_THRESHOLD
        };
        ParallelStableSort( _context.taskPool( TaskPoolType::RENDERER ), sortedLights.data(), sortedLights.size(), scratch.data(), sortDescriptor, lightSortCbk );
        {
            SharedLock<SharedMutex> r_lock( _lightLock );
            const LightList& dirLights = _lights[to_base( LightType::DIRECTIONAL )];
            sortedLights.insert( begin( sortedLights ), cbegin( dirLights ), cend( dirLights ) );
        }

    }

    LightDataBinding LightPool::uploadLightData( const RenderStage stage, const CameraSnapshot& cameraSnapshot, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const size_t stageIndex = to_size( stage );
        LightList& sortedLights = _sortedLights[stageIndex];

        ViewLightData& view = AcquireViewLightData( _viewLightData[stageIndex], _usedViewLightData[stageIndex] );
        const U32 lightCapacity = LightBufferCapacity( sortedLights.size() );
        if ( view._lightBuffer == nullptr || view._lightBuffer->getPrimitiveCount() < lightCapacity )
        {
            ShaderBufferDescriptor descriptor{};
            descriptor._ringBufferLength = (Config::MAX_FRAMES_IN_FLIGHT + 1u) * Config::MAX_LOCAL_PLAYER_COUNT;
            descriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
            descriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            descriptor._elementCount = lightCapacity;
            descriptor._elementSize = sizeof( LightProperties );
            Util::StringFormatTo( descriptor._name, "LIGHT_DATA_{}_VIEW_{}", stageIndex, _usedViewLightData[stageIndex] - 1u );
            view._lightBuffer = _context.gfx().newShaderBuffer( descriptor );
            if ( view._lightBuffer == nullptr )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Failed to allocate per-view light buffer" );
            }
        }
        if ( view._sceneBuffer == nullptr )
        {
            ShaderBufferDescriptor descriptor{};
            descriptor._ringBufferLength = (Config::MAX_FRAMES_IN_FLIGHT + 1u) * Config::MAX_LOCAL_PLAYER_COUNT;
            descriptor._usageType = BufferUsageType::CONSTANT_BUFFER;
            descriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            descriptor._elementCount = 1u;
            descriptor._elementSize = sizeof( SceneData );
            Util::StringFormatTo( descriptor._name, "LIGHT_SCENE_{}_VIEW_{}", stageIndex, _usedViewLightData[stageIndex] - 1u );
            view._sceneBuffer = _context.gfx().newShaderBuffer( descriptor );
            if ( view._sceneBuffer == nullptr )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Failed to allocate per-view scene buffer" );
            }
        }
        const U32 totalLightCount = uploadLightList( stage, sortedLights, cameraSnapshot._viewMatrix, view );

        SceneData& crtData = view._scene;
        crtData._globalData.set(
            _activeLightCount[stageIndex][to_base( LightType::DIRECTIONAL )],
            _activeLightCount[stageIndex][to_base( LightType::POINT )],
            _activeLightCount[stageIndex][to_base( LightType::SPOT )],
            0u );

        crtData._ambientColour.rgb = SceneAmbientColour( view._lights, _lightingFrame );

        {
            PROFILE_SCOPE( "LightPool::UploadLightDataToGPU", Profiler::Category::Graphics );
            if ( ShouldUploadLightData( totalLightCount ) )
            {
                memCmdInOut._bufferLocks.push_back( view._lightBuffer->writeData( { 0u, totalLightCount }, view._properties.data() ) );
            }
        }

        {
            PROFILE_SCOPE( "LightPool::UploadSceneDataToGPU", Profiler::Category::Graphics );
            memCmdInOut._bufferLocks.push_back( view._sceneBuffer->writeData( { 0u, 1u }, &crtData ) );
        }
        return { view._lightBuffer.get(), view._sceneBuffer.get() };
    }

    void LightPool::patchShadowIndices( GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        for ( size_t stageIndex = 0u; stageIndex < to_size( RenderStage::COUNT ); ++stageIndex )
        {
            for ( size_t viewIndex = 0u; viewIndex < _usedViewLightData[stageIndex]; ++viewIndex )
            {
                ViewLightData& view = _viewLightData[stageIndex][viewIndex];
                const U32 lightCount = to_U32( view._properties.size() );
                if ( PatchLightShadowIndices( view._properties, view._lights ) )
                {
                    memCmdInOut._bufferLocks.push_back( view._lightBuffer->writeData( { 0u, lightCount }, view._properties.data() ) );
                }
            }
        }
    }

    [[nodiscard]] bool LightPool::isShadowCacheInvalidated( Light* const light, const size_t movedVolumeCount )
    {
        const bool rangeChanged = light->_shadowRangeState.update( light->range() );
        bool directionalSettingsChanged = false;
        if ( light->getLightType() == LightType::DIRECTIONAL )
        {
            auto& directional = *static_cast<DirectionalLightComponent*>( light );
            directionalSettingsChanged = directional._shadowDirectionalSettings.update(
                directional.csmNearClipOffset(), directional.csmUseSceneAABBFit(), directional.shadowSourceAngle() > 0.f );
        }
        if ( rangeChanged || directionalSettingsChanged )
        {
            light->invalidateShadows();
        }

        if ( movedVolumeCount > 0u )
        {
            U32 dynamicLayers = 0u;
            bool dynamicCasterMoved = false;
            const BoundingSphere& lightBounds = light->boundingVolume();
            SharedLock<SharedMutex> r_lock( _movedSceneVolumesLock );
            DIVIDE_ASSERT( movedVolumeCount <= _movedSceneVolumes.size() );
            for ( size_t i = 0u; i < movedVolumeCount; ++i )
            {
                const MovingVolume& volume = _movedSceneVolumes[i];
                if (!volume.affectsLight(light->getLightType(), lightBounds))
                {
                    continue;
                }
                if (volume._layerMask != 0u)
                {
                    light->shadowLayersDirty(light->shadowLayersDirty() | volume._layerMask);
                }
                else
                {
                    if ( volume._staticSource )
                    {
                        light->staticShadowsDirty( true );
                    }
                    else if ( light->getLightType() == LightType::DIRECTIONAL )
                    {
                        dynamicLayers |= DynamicCascadesReachedBy( static_cast<const DirectionalLightComponent&>( *light ), volume._volume, volume._sizeCull );
                        dynamicCasterMoved = true;
                    }
                    else
                    {
                        light->dynamicShadowsDirty( true );
                    }
                    if ( light->staticShadowsDirty() && light->dynamicShadowsDirty() )
                    {
                        return true;
                    }
                }
            }
            if ( dynamicCasterMoved )
            {
                light->dynamicShadowLayersDirty( light->dynamicShadowLayersDirty() | ShadowLayersForMovedCasters( dynamicLayers, light->dynamicShadowLayers() ) );
            }
        }
        return light->staticShadowsDirty() || light->dynamicShadowsDirty();
    }

    void LightPool::updateCSMLayout( const U8 localPlayerCount, const U8 viewCount )
    {
        U32 directionalCasters = 0u;
        {
            SharedLock<SharedMutex> r_lock( _lightLock );
            for ( Light* light : _lights[to_base( LightType::DIRECTIONAL )] )
            {
                // Nothing keeps the shadows of a player without a view up to date, so they must not find them on return.
                ReleaseShadowSlots( *light, viewCount );
                if ( light->enabled() && light->castsShadows() )
                {
                    ++directionalCasters;
                }
            }
        }

        const CSMSlotLayout layout = ShadowMap::RequiredCSMLayout( _context.config(), directionalCasters, localPlayerCount );
        const bool shadowMapsRecreated = ShadowMap::updateCSMLayout( _context.gfx(), layout );

        SharedLock<SharedMutex> r_lock( _lightLock );
        for ( Light* light : _lights[to_base( LightType::DIRECTIONAL )] )
        {
            // A light of a scene that was loading or inactive missed the changes made meanwhile.
            DirectionalLightComponent& sun = static_cast<DirectionalLightComponent&>( *light );
            if ( sun.csmSplitCount() != layout._cascadesPerSlot )
            {
                ReleaseShadowSlots( sun, 0u );
                sun.setCascadeCount( layout._cascadesPerSlot );
            }
            if ( shadowMapsRecreated )
            {
                sun.clearShadowArrayOffsets();
                sun.invalidateShadows();
            }
        }
    }

    void LightPool::releaseShadowMaps()
    {
        SharedLock<SharedMutex> r_lock( _lightLock );
        for ( const LightList& lights : _lights )
        {
            for ( Light* light : lights )
            {
                ReleaseShadowSlots( *light, 0u );
            }
        }
    }

    void LightPool::preRenderAllPasses( const Camera* playerCamera, const LightingFrame& lightingFrame )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        _lightingFrame = lightingFrame;

        // Gather under the lock and release it before Parallel_For waits on its helpers.
        _boundsUpdateLights.resize( 0 );
        std::array<size_t, to_base( LightType::COUNT ) + 1u> offsets{};
        {
            SharedLock<SharedMutex> r_lock( _lightLock );
            for ( size_t i = 0u; i < _lights.size(); ++i )
            {
                const LightList& list = _lights[i];
                _boundsUpdateLights.insert( cend( _boundsUpdateLights ), cbegin( list ), cend( list ) );
                offsets[i + 1u] = _boundsUpdateLights.size();
            }
        }

        const U32 lightCount = to_U32( _boundsUpdateLights.size() );
        const auto updateBounds = [this, playerCamera]( const U32 start, const U32 end )
        {
            for ( U32 i = start; i < end; ++i )
            {
                _boundsUpdateLights[i]->updateBoundingVolume( playerCamera );
            }
        };
        if ( lightCount < Config::Lighting::PARALLEL_BOUNDS_UPDATE_THRESHOLD )
        {
            updateBounds( 0u, lightCount );
        }
        else
        {
            const ParallelForDescriptor descriptor
            {
                ._iterCount = lightCount,
                ._partitionSize = Config::Lighting::BOUNDS_UPDATE_PARTITION_SIZE,
                ._priority = TaskPriority::DONT_CARE
            };
            Parallel_For( _context.taskPool( TaskPoolType::RENDERER ), descriptor, updateBounds );
        }

        // PostFX records before the shadow pass. Check current candidates without waiting for slot selection.
        const auto& shadows = _context.config().rendering.shadowMapping;
        const auto contributes = [&]( const LightType type )
        {
            const size_t index = to_base( type );
            for ( size_t i = offsets[index]; i < offsets[index + 1u]; ++i )
            {
                const Light* light = _boundsUpdateLights[i];
                const LightContribution output = contribution( *light );
                if ( output._visible && light->enabled() && light->castsShadows() && light->range() > 0.f &&
                     ScatteringForLight( *light, output._intensity ).w > 0.f && IsLightInViewFrustum( playerCamera->getFrustum(), light ) )
                {
                    return true;
                }
            }
            return false;
        };
        s_hasVolumetricScatterCandidate = shadows.enabled &&
            ((shadows.csm.enabled && lightTypeEnabled( LightType::DIRECTIONAL ) && contributes( LightType::DIRECTIONAL )) ||
             (shadows.spot.enabled && lightTypeEnabled( LightType::SPOT ) && contributes( LightType::SPOT )));

        if ( _shadowBufferDirty )
        {
            s_shadowBuffer->incQueue();
            _shadowBufferDirty = false;
        }

        _usedViewLightData.fill( 0u );
        for ( ViewLightDataList& views : _viewLightData )
        {
            for ( ViewLightData& view : views )
            {
                if ( view._lightBuffer != nullptr )
                {
                    view._lightBuffer->incQueue();
                }
                if ( view._sceneBuffer != nullptr )
                {
                    view._sceneBuffer->incQueue();
                }
            }
        }
    }

    void LightPool::drawLightImpostors( GFX::CommandBuffer& bufferInOut ) const
    {
        if ( !lightImpostorsEnabled() )
        {
           return;
        }

        static const SamplerDescriptor iconSampler = {
            ._mipSampling = TextureMipSampling::NONE,
            ._wrapU = TextureWrap::REPEAT,
            ._wrapV = TextureWrap::REPEAT,
            ._wrapW = TextureWrap::REPEAT,
            ._anisotropyLevel = 0u
        };

        const size_t viewCount = _usedViewLightData[to_base( RenderStage::DISPLAY )];
        const U32 totalLightCount = viewCount == 0u ? 0u :
            to_U32( _viewLightData[to_base( RenderStage::DISPLAY )][viewCount - 1u]._properties.size() );
        if ( totalLightCount > 0u )
        {
            PipelineDescriptor pipelineDescriptor{};
            pipelineDescriptor._shaderProgramHandle = s_lightImpostorShader;
            pipelineDescriptor._primitiveTopology = PrimitiveTopology::POINTS;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _context.gfx().newPipeline( pipelineDescriptor );
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );

                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, s_lightIconsTexture, iconSampler );
            }

            GenericDrawCommand& drawCmd = GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
            drawCmd._drawCount = to_U16( totalLightCount );
        }
    }

}
