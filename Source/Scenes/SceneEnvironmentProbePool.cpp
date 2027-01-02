// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/SceneEnvironmentProbePool.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Scenes/Headers/Scene.h"
#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/PushConstants.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Headers/SceneShaderData.h"

namespace Divide {
namespace {

    constexpr bool s_AlwaysRefreshSkyLight = false;
    constexpr bool s_AlwaysProcessFullProbeRefreshPerFrame = false;

    NO_DESTROY Mutex s_queueLock;
    constexpr U16 s_IrradianceTextureSize = 32u;
    constexpr U16 s_LUTTextureSize = 128u;

    NO_DESTROY SceneEnvironmentProbePool::FilterQueue s_filters;
    // Published before recording workers start. Capture recording only changes the next pass's mapping.
    struct PublishedProbe
    {
        BoundingBox _bounds;
        U16 _layer;
    };
    fixed_vector<PublishedProbe, Config::MAX_REFLECTIVE_PROBES_PER_PASS, false> g_publishedProbes;

    // Players may reuse a layer before the earlier player's commands execute.
    struct CaptureResult
    {
        I64              _owner{ -1 };
        std::atomic_bool _failed{ false };
    };
    std::array<CaptureResult, Config::MAX_REFLECTIVE_PROBES_PER_PASS * Config::MAX_LOCAL_PLAYER_COUNT> g_captures{};
    size_t g_captureCount = 0u;
    U64    g_captureFrame = U64_MAX;
    std::atomic_bool g_skyFailed{ false };
    std::atomic_bool g_lutFailed{ false };
    std::array<SceneEnvironmentProbePool::FilterResult, Config::MAX_REFLECTIVE_PROBES_PER_PASS + 1u> g_filterResults{};

}

NO_DESTROY vector<DebugView_ptr> SceneEnvironmentProbePool::s_debugViews;

RenderTargetHandle SceneEnvironmentProbePool::s_reflection;
RenderTargetHandle SceneEnvironmentProbePool::s_prefiltered;
RenderTargetHandle SceneEnvironmentProbePool::s_irradiance;
RenderTargetHandle SceneEnvironmentProbePool::s_brdfLUT;
Handle<ShaderProgram> SceneEnvironmentProbePool::s_previewShader = INVALID_HANDLE<ShaderProgram>;
Handle<ShaderProgram> SceneEnvironmentProbePool::s_irradianceComputeShader = INVALID_HANDLE<ShaderProgram>;
Handle<ShaderProgram> SceneEnvironmentProbePool::s_prefilterComputeShader = INVALID_HANDLE<ShaderProgram>;
Handle<ShaderProgram> SceneEnvironmentProbePool::s_lutComputeShader = INVALID_HANDLE<ShaderProgram>;
Pipeline* SceneEnvironmentProbePool::s_pipelineCalcPrefiltered = nullptr;
Pipeline* SceneEnvironmentProbePool::s_pipelineCalcIrradiance = nullptr;
bool SceneEnvironmentProbePool::s_debuggingSkyLight = false;
bool SceneEnvironmentProbePool::s_skyLightNeedsRefresh = true;
U32 SceneEnvironmentProbePool::s_skyLightRevision = 0u;
bool SceneEnvironmentProbePool::s_skyLightStale = false;
bool SceneEnvironmentProbePool::s_lutTextureDirty = true;

SceneEnvironmentProbePool::SceneEnvironmentProbePool(Scene& parentScene) noexcept
    : SceneComponent(parentScene)
{

}

SceneEnvironmentProbePool::~SceneEnvironmentProbePool() 
{
}

bool SceneEnvironmentProbePool::FilterQueue::pending( const U16 layer ) const noexcept
{
    return eastl::find( _layers.begin(), _layers.end(), layer ) != _layers.end();
}

bool SceneEnvironmentProbePool::FilterQueue::filtering( const U16 layer ) const noexcept
{
    return !empty() && front() == layer && stage() == ComputationStages::FILTER_LIGHTING;
}

void SceneEnvironmentProbePool::FilterQueue::enqueue( const U16 layer, const I64 owner )
{
    DIVIDE_ASSERT( layer <= SkyProbeLayerIndex() );
    if ( !pending( layer ) )
    {
        if ( layer < _slices.size() )
        {
            if ( _slices[layer]._owner != owner )
            {
                for ( ProbeSlice& slice : _slices )
                {
                    if ( slice._owner == owner )
                    {
                        slice._owner = 0;
                    }
                }
                _slices[layer]._owner           = owner;
                _slices[layer]._filtered        = false;
                _slices[layer]._needsRepair     = false;
            }
        }
        _layers.push_back( layer );
    }
}

U16 SceneEnvironmentProbePool::FilterQueue::ownedLayer( const I64 owner ) const noexcept
{
    if ( owner != 0 )
    {
        for ( U16 layer = 0u; layer < _slices.size(); ++layer )
        {
            if ( _slices[layer]._owner == owner )
            {
                return layer;
            }
        }
    }
    return SkyProbeLayerIndex();
}

U16 SceneEnvironmentProbePool::FilterQueue::sampleLayer( const I64 owner ) const noexcept
{
    const U16 layer = ownedLayer( owner );
    // Recaptures keep the previous pair through source mip generation. Both outputs
    // are replaced together before scene draws consume this snapshot.
    if ( layer < _slices.size() && !_slices[layer]._needsRepair &&
         ( _slices[layer]._filtered || ( !_slices[layer]._retired && filtering( layer ) ) ) )
    {
        return layer;
    }
    return SkyProbeLayerIndex();
}

U16 SceneEnvironmentProbePool::SampleLayer( const float3& position ) noexcept
{
    U16 layer        = SkyProbeLayerIndex();
    F32 bestDistance = F32_MAX;
    for ( const PublishedProbe& probe : g_publishedProbes )
    {
        if ( probe._bounds.containsPoint( position ) )
        {
            const F32 distance = probe._bounds.getCenter().distanceSquared( position );
            if ( distance < bestDistance )
            {
                bestDistance = distance;
                layer        = probe._layer;
            }
        }
    }
    return layer;
}

void SceneEnvironmentProbePool::publishProbeLayers( GFXDevice& context ) const
{
    g_publishedProbes.clear();
    std::array<bool, Config::MAX_REFLECTIVE_PROBES_PER_PASS> enabled{};
    std::array<bool, Config::MAX_REFLECTIVE_PROBES_PER_PASS> resident{};
    SceneShaderData& data = *context.sceneData();
    lockProbeList();
    size_t onDemandCount = 0u;
    for ( const EnvironmentProbeComponent* probe : getLocked() )
    {
        if ( probe->enabled() )
        {
            if ( probe->updateType() != EnvironmentProbeComponent::UpdateType::ALWAYS )
            {
                ++onDemandCount;
            }
            const U16 owned = s_filters.ownedLayer( probe->getGUID() );
            if ( owned < resident.size() )
            {
                resident[owned] = true;
            }
            const U16 layer = s_filters.sampleLayer( probe->getGUID() );
            if ( layer < enabled.size() )
            {
                enabled[layer] = true;
                const BoundingBox& bounds = probe->getBounds();
                g_publishedProbes.push_back( PublishedProbe{ bounds, layer } );
                data.probeData( layer, bounds.getCenter(), bounds.getHalfExtent() );
            }
        }
    }
    // Restore displaced one-shot probes when capacity returns without continuously evicting other clean probes.
    bool restoreOnDemand = false;
    {
        LockGuard<Mutex> guard( s_queueLock );
        restoreOnDemand = s_filters.fitsOnDemand( onDemandCount );
    }
    for ( EnvironmentProbeComponent* probe : getLocked() )
    {
        if ( probe->enabled() && ( restoreOnDemand || probe->updateType() == EnvironmentProbeComponent::UpdateType::ALWAYS ) &&
             s_filters.ownedLayer( probe->getGUID() ) == SkyProbeLayerIndex() )
        {
            probe->dirty( true );
        }
    }
    unlockProbeList();
    for ( U16 layer = 0u; layer < enabled.size(); ++layer )
    {
        if ( !resident[layer] )
        {
            s_filters.forgetLayer( layer );
        }
        data.probeState( layer, enabled[layer] );
    }
}

void SceneEnvironmentProbePool::FilterQueue::finishFilter( const U16 layer, FilterResult& resultInOut )
{
    // A discarded buffer issues no dispatches. Reset the counts even for retired owners.
    const U32 expected = std::exchange( resultInOut._expected, 0u );
    const U32 issued   = resultInOut._issued.exchange( 0u, std::memory_order_relaxed );
    DIVIDE_ASSERT( expected > 0u && issued <= expected );
    if ( layer == SkyProbeLayerIndex() )
    {
        if ( issued != expected )
        {
            enqueue( layer );
        }
        return;
    }

    ProbeSlice& slice = _slices[layer];
    if ( !slice._filtered || slice._owner == 0 )
    {
        // A different owner has already claimed the source or the probe has been retired.
        return;
    }
    if ( issued == expected )
    {
        slice._needsRepair = false;
        return;
    }

    // A partial write must stay hidden through retries until every mip and irradiance dispatch runs.
    slice._filtered    = issued == 0u && slice._hadFilteredPair;
    slice._needsRepair = !slice._filtered;
    enqueue( layer, slice._owner );
}

void SceneEnvironmentProbePool::FilterQueue::advance()
{
    DIVIDE_ASSERT( !empty() );
    switch ( _stage )
    {
        case ComputationStages::MIP_MAP_SOURCE:
            _stage = ComputationStages::FILTER_LIGHTING;
            break;
        case ComputationStages::FILTER_LIGHTING:
            if ( front() < _slices.size() )
            {
                ProbeSlice& slice = _slices[front()];
                slice._hadFilteredPair = slice._filtered;
                slice._filtered        = !slice._retired;
                slice._retired         = false;
            }
            _layers.erase( _layers.begin() );
            _stage = ComputationStages::MIP_MAP_SOURCE;
            break;
        default:
            DIVIDE_UNEXPECTED_CALL();
    }
}

bool SceneEnvironmentProbePool::LayerPending( const U16 layer ) noexcept
{
    LockGuard<Mutex> lock( s_queueLock );
    return s_filters.pending( layer );
}

bool SceneEnvironmentProbePool::FilterQueue::fitsOnDemand( const size_t count ) const noexcept
{
    // Disabled probes and retained scenes can still hold persistent reservations.
    size_t capacity = 0u;
    for ( const ProbeSlice& slice : _slices )
    {
        if ( !slice._locked )
        {
            ++capacity;
        }
    }
    return count <= capacity;
}

void SceneEnvironmentProbePool::FilterQueue::forgetLayer( const U16 layer ) noexcept
{
    // Retire only the identity. Outstanding filter reads and persistent reservations still own the slice.
    _slices[layer]._owner           = 0;
    _slices[layer]._filtered        = false;
    _slices[layer]._needsRepair     = false;
}

void SceneEnvironmentProbePool::FilterQueue::retireFiltered() noexcept
{
    for ( U16 layer = 0u; layer < _slices.size(); ++layer )
    {
        _slices[layer]._filtered = false;
        _slices[layer]._retired  = pending( layer );
    }
}

void SceneEnvironmentProbePool::FilterQueue::beginPass() noexcept
{
    for ( ProbeSlice& slice : _slices )
    {
        slice._available = !slice._locked;
    }
}

U16 SceneEnvironmentProbePool::FilterQueue::allocateSlice( const bool lock, const U16 preferred, const I64 owner ) noexcept
{
    constexpr U16 INVALID = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
    const U16 resident = ownedLayer( owner );
    if ( !lock && resident < INVALID && pending( resident ) )
    {
        return INVALID;
    }

    // Promotion may reserve a pending source. Refresh still checks for outstanding reads.
    const auto usable = [this, lock]( const U16 index )
    {
        return !_slices[index]._locked && ( lock || ( _slices[index]._available && !pending( index ) ) );
    };
    U16 layer = resident < INVALID ? resident : preferred;
    if ( layer >= INVALID || !usable( layer ) ||
         ( _slices[layer]._owner != 0 && _slices[layer]._owner != owner ) )
    {
        U16 fallback = INVALID;
        for ( U16 i = 0u; i < INVALID; ++i )
        {
            if ( usable( i ) )
            {
                if ( _slices[i]._owner == 0 )
                {
                    fallback = i;
                    break;
                }
                if ( fallback == INVALID )
                {
                    fallback = i;
                }
            }
        }
        layer = fallback;
    }
    if ( layer == INVALID )
    {
        return INVALID;
    }
    _slices[layer]._available = false;
    _slices[layer]._locked    = lock;
    return layer;
}

void SceneEnvironmentProbePool::FilterQueue::unlockSlice( const U16 slice ) noexcept
{
    _slices[slice]._locked    = false;
    _slices[slice]._available = true;
}

U16 SceneEnvironmentProbePool::AllocateSlice( const bool lock, const U16 preferred, const I64 owner )
{
    LockGuard<Mutex> guard( s_queueLock );
    return s_filters.allocateSlice( lock, preferred, owner );
}

void SceneEnvironmentProbePool::UnlockSlice( const U16 slice ) noexcept
{
    LockGuard<Mutex> guard( s_queueLock );
    s_filters.unlockSlice( slice );
}

void SceneEnvironmentProbePool::OnStartup(GFXDevice& context) {
    SkyLightNeedsRefresh(true);

    g_publishedProbes.clear();
    s_filters = FilterQueue{};
    g_captureCount    = 0u;
    g_captureFrame    = U64_MAX;
    g_skyFailed       = false;
    g_lutFailed       = false;
    s_skyLightStale   = false;
    s_lutTextureDirty = true;
    for ( FilterResult& result : g_filterResults )
    {
        result._expected = 0u;
        result._issued   = 0u;
    }

    // Reflection Targets
    const SamplerDescriptor reflectionSampler = {
        ._mipSampling = TextureMipSampling::LINEAR,
        ._wrapU = TextureWrap::CLAMP_TO_EDGE,
        ._wrapV = TextureWrap::CLAMP_TO_EDGE,
        ._wrapW = TextureWrap::CLAMP_TO_EDGE,
        ._anisotropyLevel = context.context().config().rendering.maxAnisotropicFilteringLevel
    };

    const U32 reflectRes = to_U32(context.context().config().rendering.reflectionProbeResolution);
    {
        TextureDescriptor environmentDescriptor{};
        environmentDescriptor._texType = TextureType::TEXTURE_CUBE_ARRAY;
        environmentDescriptor._dataType = GFXDataFormat::FLOAT_16;
        environmentDescriptor._packing = GFXImagePacking::UNNORMALIZED;
        environmentDescriptor._layerCount = Config::MAX_REFLECTIVE_PROBES_PER_PASS + 1u;
        environmentDescriptor._mipMappingState = MipMappingState::MANUAL;

        TextureDescriptor depthDescriptor{};
        depthDescriptor._texType = TextureType::TEXTURE_CUBE_ARRAY;
        depthDescriptor._dataType = GFXDataFormat::FLOAT_32;
        depthDescriptor._baseFormat = GFXImageFormat::RED;
        depthDescriptor._packing = GFXImagePacking::DEPTH;
        depthDescriptor._layerCount = Config::MAX_REFLECTIVE_PROBES_PER_PASS + 1u;
        depthDescriptor._mipMappingState = MipMappingState::MANUAL;

        RenderTargetDescriptor desc = {};
        desc._attachments = 
        {
            InternalRTAttachmentDescriptor{ environmentDescriptor, reflectionSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0, },
            InternalRTAttachmentDescriptor{ depthDescriptor, reflectionSampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 },
        };

        desc._name = "ReflectionEnvMap";
        desc._resolution.set(reflectRes, reflectRes);
        s_reflection = context.renderTargetPool().allocateRT(desc);
        s_reflection._rt->allowSkippedDraws( true );

        AddImageUsageFlag( environmentDescriptor, ImageUsage::SHADER_WRITE );
        desc._attachments = 
        {
            InternalRTAttachmentDescriptor{ environmentDescriptor, reflectionSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
        };
        desc._name = "PrefilteredEnvMap";
        s_prefiltered = context.renderTargetPool().allocateRT(desc);
        desc._name = "IrradianceEnvMap";
        desc._resolution.set(s_IrradianceTextureSize, s_IrradianceTextureSize);
        s_irradiance = context.renderTargetPool().allocateRT(desc);
    }
    {
        TextureDescriptor environmentDescriptor{};
        environmentDescriptor._dataType = GFXDataFormat::FLOAT_16;
        environmentDescriptor._baseFormat = GFXImageFormat::RG;
        environmentDescriptor._packing = GFXImagePacking::UNNORMALIZED;
        environmentDescriptor._mipMappingState = MipMappingState::OFF;
        AddImageUsageFlag( environmentDescriptor, ImageUsage::SHADER_WRITE);

        RenderTargetDescriptor desc = {};
        desc._attachments = 
        {
            InternalRTAttachmentDescriptor{ environmentDescriptor, reflectionSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
        };
        desc._name = "BrdfLUT";
        desc._resolution.set(s_LUTTextureSize, s_LUTTextureSize);
        s_brdfLUT = context.renderTargetPool().allocateRT(desc);
    }
    {
        ShaderModuleDescriptor vertModule = {};
        vertModule._moduleType = ShaderType::VERTEX;
        vertModule._sourceFile = "baseVertexShaders.glsl";
        vertModule._variant = "FullScreenQuad";

        ShaderModuleDescriptor fragModule = {};
        fragModule._moduleType = ShaderType::FRAGMENT;
        fragModule._sourceFile = "fbPreview.glsl";
        fragModule._variant = "Cube";

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back(vertModule);
        shaderDescriptor._modules.push_back(fragModule);

        ResourceDescriptor<ShaderProgram> shadowPreviewShader("fbPreview.Cube", shaderDescriptor );
        shadowPreviewShader.waitForReady(true);
        s_previewShader = CreateResource(shadowPreviewShader);
    }
    {
        ShaderModuleDescriptor computeModule = {};
        computeModule._moduleType = ShaderType::COMPUTE;
        computeModule._sourceFile = "irradianceCalc.glsl";

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back(computeModule);
        shaderDescriptor._globalDefines.emplace_back( "imgSizeX PushData0[0].x" );
        shaderDescriptor._globalDefines.emplace_back( "imgSizeY PushData0[0].y" );
        shaderDescriptor._globalDefines.emplace_back( "layerIndex PushData0[0].z" );

        {
            shaderDescriptor._modules.back()._variant = "Irradiance";

            ResourceDescriptor<ShaderProgram> irradianceShader("IrradianceCalc", shaderDescriptor );
            irradianceShader.waitForReady(true);
            s_irradianceComputeShader = CreateResource(irradianceShader);
        }
        {
            shaderDescriptor._modules.back()._variant = "LUT";
            ResourceDescriptor<ShaderProgram> lutShader("LUTCalc", shaderDescriptor );
            lutShader.waitForReady(true);
            s_lutComputeShader = CreateResource(lutShader);
        }
        {
            shaderDescriptor._modules.back()._variant = "PreFilter";
            shaderDescriptor._globalDefines.emplace_back( "mipLevel uint(PushData0[1].x)" );
            shaderDescriptor._globalDefines.emplace_back( "roughness PushData0[1].y" );
            ResourceDescriptor<ShaderProgram> prefilterShader("PrefilterEnv", shaderDescriptor );
            prefilterShader.waitForReady(true);
            s_prefilterComputeShader = CreateResource(prefilterShader);
        }
    }
    {
        PipelineDescriptor pipelineDescriptor{};
        pipelineDescriptor._stateBlock = context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = s_prefilterComputeShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        s_pipelineCalcPrefiltered = context.newPipeline(pipelineDescriptor);
    }
    {
        PipelineDescriptor pipelineDescriptor{};
        pipelineDescriptor._stateBlock = context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = s_irradianceComputeShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        s_pipelineCalcIrradiance = context.newPipeline(pipelineDescriptor);
    }
}

void SceneEnvironmentProbePool::OnShutdown(GFXDevice& context) {
    DestroyResource(s_previewShader);
    DestroyResource(s_irradianceComputeShader);
    DestroyResource(s_prefilterComputeShader);
    DestroyResource(s_lutComputeShader);

    // A start that failed before OnStartup() may not have a render target pool either
    for ( RenderTargetHandle* handle : { &s_reflection, &s_prefiltered, &s_irradiance, &s_brdfLUT } )
    {
        if ( handle->_rt != nullptr )
        {
            DIVIDE_EXPECTED_CALL( context.renderTargetPool().deallocateRT( *handle ) );
        }
    }

    if (!s_debugViews.empty()) {
        for (const DebugView_ptr& view : s_debugViews) {
            context.removeDebugView(view.get());
        }
        s_debugViews.clear();
    }
    s_pipelineCalcPrefiltered = nullptr;
    s_pipelineCalcIrradiance = nullptr;

    g_publishedProbes.clear();
    s_filters = FilterQueue{};
}

RenderTargetHandle SceneEnvironmentProbePool::ReflectionTarget() noexcept {
    return s_reflection;
}

RenderTargetHandle SceneEnvironmentProbePool::PrefilteredTarget() noexcept {
    return s_prefiltered;
}

RenderTargetHandle SceneEnvironmentProbePool::IrradianceTarget() noexcept {
    return s_irradiance;
}

U32 SceneEnvironmentProbePool::RoughnessMipCount(const U16 probeResolution) noexcept
{
    const U32 lastMip = to_U32(std::log2(std::max<U16>(probeResolution, 2u)));
    return lastMip > Config::REFLECTION_PROBE_ROUGHNESS_TAIL_MIPS ? lastMip - Config::REFLECTION_PROBE_ROUGHNESS_TAIL_MIPS : 1u;
}

RenderTargetHandle SceneEnvironmentProbePool::BRDFLUTTarget() noexcept {
    return s_brdfLUT;
}

const EnvironmentProbeList& SceneEnvironmentProbePool::sortAndGetLocked(const float3& position) {
    eastl::sort(begin(_envProbes),
                end(_envProbes),
                [&position](const auto& a, const auto& b) noexcept -> bool {
                    // A continuously dirty nearby probe must not monopolise the first slice that becomes free.
                    if ( a->_lastCaptureFrame != b->_lastCaptureFrame )
                    {
                        return a->_lastCaptureFrame < b->_lastCaptureFrame;
                    }
                    return a->distanceSqTo(position) < b->distanceSqTo(position);
                });

    return _envProbes;
}

void SceneEnvironmentProbePool::Prepare()
{
    // Each capture clears its own faces. Keep the source intact until filter bind results arrive.
    LockGuard<Mutex> lock( s_queueLock );
    s_filters.beginPass();
}

void SceneEnvironmentProbePool::UpdateSkyLight(GFXDevice& context, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut) {
    PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

    if ( s_lutTextureDirty || g_lutFailed.exchange( false ) )
    {
        PROFILE_SCOPE("Upadate LUT", Profiler::Category::Graphics);

        PipelineDescriptor pipelineDescriptor{};
        pipelineDescriptor._stateBlock = context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = s_lutComputeShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;

        const Pipeline* pipelineCalcLut = context.newPipeline(pipelineDescriptor);

        auto* const bind   = GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut );
        bind->_pipeline    = pipelineCalcLut;
        bind->_bindFailure = &g_lutFailed;

        Handle<Texture> brdfLutTexture = SceneEnvironmentProbePool::BRDFLUTTarget()._rt->getAttachment(RTAttachmentType::COLOUR)->texture();
        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);

        const ImageView targetView = Get(brdfLutTexture)->getView( TextureType::TEXTURE_2D, { 0u, 1u }, { 0u, 1u });
        
        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back(TextureLayoutChange
        {
            ._targetView = targetView,
            ._sourceLayout = ImageUsage::SHADER_READ,
            ._targetLayout = ImageUsage::SHADER_WRITE
        });

        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE );
        Set(binding._data, targetView, ImageUsage::SHADER_WRITE);

        // Must match THREADS in irradianceCalc.glsl --Compute.LUT.
        constexpr U32 LUT_THREADS = 16u;
        const U32 groupsX = (to_U32( s_LUTTextureSize ) + LUT_THREADS - 1u) / LUT_THREADS;
        const U32 groupsY = groupsX;
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(bufferInOut)->_workGroupSize = { groupsX, groupsY, 1 };

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back(TextureLayoutChange
        {
            ._targetView = targetView,
            ._sourceLayout = ImageUsage::SHADER_WRITE,
            ._targetLayout = ImageUsage::SHADER_READ
        });

        GFX::ComputeMipMapsCommand computeMipMapsCommand{};
        computeMipMapsCommand._texture = brdfLutTexture;
        computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
        GFX::EnqueueCommand( bufferInOut, computeMipMapsCommand );

        s_lutTextureDirty = false;
        ++s_skyLightRevision;
    }

    if ( SkyLightNeedsRefresh() && !LayerPending( SkyProbeLayerIndex() ) )
    {
        PROFILE_SCOPE( "Upadate Sky Probe", Profiler::Category::Graphics );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut)->_scopeName = "SkyLight Pass";

        RenderPassParams params = {};

        params._target = SceneEnvironmentProbePool::ReflectionTarget()._targetID;
        params._stagePass = 
        {
            ._stage = RenderStage::REFLECTION,
            ._passType = RenderPassType::COUNT,
            ._index = SkyProbeLayerIndex(),
            ._variant = static_cast<RenderStagePass::VariantType>(ReflectorType::CUBE)
        };

        params._drawMask &= ~(1u << to_base(RenderPassParams::Flags::DRAW_DYNAMIC_NODES));
        params._drawMask &= ~(1u << to_base(RenderPassParams::Flags::DRAW_STATIC_NODES));
        params._drawMask &= ~(1u << to_base(RenderPassParams::Flags::DRAW_TRANSLUCENT_NODES));

        params._targetDescriptorPrePass._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = false;
        params._clearDescriptorPrePass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;

        params._targetDescriptorMainPass._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
        params._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )] = { FColour4{ DefaultColours::BLUE.rgb, 0.f }, true }; // Alpha 0: no sky

        params._targetDescriptorPrePass._bindFailure  = &g_skyFailed;
        params._targetDescriptorMainPass._bindFailure = &g_skyFailed;
        context.generateCubeMap(params,
                                SkyProbeLayerIndex(),
                                VECTOR3_ZERO,
                                float2(0.1f, 100.f),
                                bufferInOut,
                                memCmdInOut);


        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);

        ProcessEnvironmentMap( SkyProbeLayerIndex(), 0 );

        SkyLightNeedsRefresh(false);
        s_skyLightStale = false;
    }
    {
        LockGuard<Mutex> w_lock(s_queueLock);
        // This buffer is submitted before reflection captures, so the final read precedes reuse in the same frame.
        while ( !s_filters.empty() )
        {
            // Another player can recapture the layer before this frame's binds execute.
            const U16 layer = s_filters.front();
            FilterResult& result = g_filterResults[layer];
            if ( result._expected != 0u )
            {
                break;
            }
            ProcessEnvironmentMapInternal( layer, s_filters.stage(), bufferInOut );
            s_filters.advance();
            if ( layer == SkyProbeLayerIndex() && s_filters.stage() == ComputationStages::MIP_MAP_SOURCE )
            {
                ++s_skyLightRevision;
            }
            if ( !s_AlwaysProcessFullProbeRefreshPerFrame || s_filters.stage() == ComputationStages::MIP_MAP_SOURCE )
            {
                break;
            }
        }
    }
    {
        PROFILE_SCOPE( "Upadate Descriptor Sets", Profiler::Category::Graphics );

        RTAttachment* prefiltered = SceneEnvironmentProbePool::PrefilteredTarget()._rt->getAttachment(RTAttachmentType::COLOUR);
        RTAttachment* irradiance = SceneEnvironmentProbePool::IrradianceTarget()._rt->getAttachment(RTAttachmentType::COLOUR);
        RTAttachment* brdfLut = SceneEnvironmentProbePool::BRDFLUTTarget()._rt->getAttachment(RTAttachmentType::COLOUR);

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerFrameSlot::ENV_PREFILTERED, ShaderStageVisibility::COMPUTE );
            Set( binding._data, prefiltered->texture(), prefiltered->_descriptor._sampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerFrameSlot::ENV_IRRADIANCE, ShaderStageVisibility::COMPUTE );
            Set( binding._data, irradiance->texture(), irradiance->_descriptor._sampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerFrameSlot::BRDF_LUT, ShaderStageVisibility::COMPUTE );
            Set( binding._data, brdfLut->texture(), brdfLut->_descriptor._sampler );
        }
    }
}

void SceneEnvironmentProbePool::ProcessEnvironmentMap( const U16 layerID, const I64 owner )
{
    LockGuard<Mutex> w_lock(s_queueLock);
    s_filters.enqueue( layerID, owner );
}

void SceneEnvironmentProbePool::ProcessEnvironmentMapInternal( const U16 layerID,
                                                              const ComputationStages stage,
                                                              GFX::CommandBuffer& bufferInOut )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    // This entire sequence is based on this awesome blog post by Bruno Opsenica: https://bruop.github.io/ibl/
    switch (stage)
    {
        case ComputationStages::MIP_MAP_SOURCE:
        {
            PROFILE_SCOPE( "Generate Mipmaps", Profiler::Category::Graphics );

            auto scopeCmd  = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut );
            Util::StringFormatTo( scopeCmd->_scopeName, "Process environment map #{}-MipMapsSource", layerID);
            RTAttachment* sourceAtt = SceneEnvironmentProbePool::ReflectionTarget()._rt->getAttachment(RTAttachmentType::COLOUR);

            GFX::ComputeMipMapsCommand computeMipMapsCommand = {};
            computeMipMapsCommand._layerRange = { layerID, 1 };
            computeMipMapsCommand._texture = sourceAtt->texture();
            computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
            GFX::EnqueueCommand(bufferInOut, computeMipMapsCommand);

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
        } break;
        case ComputationStages::FILTER_LIGHTING:
        {
            PrefilterEnvMap( layerID, bufferInOut );
            ComputeIrradianceMap( layerID, bufferInOut );
        } break;
        case ComputationStages::COUNT:
        default:
            DIVIDE_UNEXPECTED_CALL();

    }
}

void SceneEnvironmentProbePool::PrefilterEnvMap(const U16 layerID, GFX::CommandBuffer& bufferInOut)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    RTAttachment* sourceAtt = SceneEnvironmentProbePool::ReflectionTarget()._rt->getAttachment(RTAttachmentType::COLOUR);
    RTAttachment* destinationAtt = SceneEnvironmentProbePool::PrefilteredTarget()._rt->getAttachment(RTAttachmentType::COLOUR);
    const ResourcePtr<Texture> sourceTex = Get(sourceAtt->texture());

    auto scopeCmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut);
    Util::StringFormatTo( scopeCmd->_scopeName, "PreFilter environment map #{}", layerID);

    GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = s_pipelineCalcPrefiltered;

    // width is the width/length of a single face of our cube map
    const U16 width = sourceTex->width();
    {
        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::COMPUTE );
        Set( binding._data, sourceTex->getView(), sourceAtt->_descriptor._sampler );
    }

    ImageView destinationImage = Get(destinationAtt->texture())->getView(TextureType::TEXTURE_CUBE_ARRAY, { 0u, ALL_MIPS }, { 0u , ALL_LAYERS });

    const F32 fWidth = to_F32(width);

    PushConstantsStruct fastData{};
    fastData.data[0]._vec[0].xyz.set(fWidth, fWidth, to_F32(layerID));

    const F32 maxMipLevel = to_F32(std::log2(fWidth));
    const F32 roughnessMipCount = to_F32(RoughnessMipCount(width));
    for (F32 mipLevel = 0u; mipLevel <= maxMipLevel; ++mipLevel) 
    {
        destinationImage._subRange._mipLevels = { to_U8(mipLevel), 1u };

        const F32 roughness = std::min(mipLevel / roughnessMipCount, 1.f);
        fastData.data[0]._vec[1].xy.set(mipLevel, roughness);
        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut)->_fastData = fastData;
        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back(TextureLayoutChange
        {
            ._targetView = destinationImage,
            ._sourceLayout = ImageUsage::SHADER_READ,
            ._targetLayout = ImageUsage::SHADER_WRITE
        });

        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE );
        Set(binding._data, destinationImage, ImageUsage::SHADER_WRITE);

        // Dispatch enough groups to cover the entire _mipped_ face
        const U16 mipWidth = width / to_U16(std::pow(2.f, mipLevel));
        auto* const dispatch = GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut );
        dispatch->_workGroupSize = { std::max( 1u, mipWidth / 8u ), std::max( 1u, mipWidth / 8u ), 1u };
        dispatch->_issuedCount   = &g_filterResults[layerID]._issued;
        ++g_filterResults[layerID]._expected;

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back(TextureLayoutChange
        {
            ._targetView = destinationImage,
            ._sourceLayout = ImageUsage::SHADER_WRITE,
            ._targetLayout = ImageUsage::SHADER_READ
        });
    }

    // The compute dispatch writes every destination mip explicitly; generating mipmaps would overwrite those results.
    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
}

void SceneEnvironmentProbePool::ComputeIrradianceMap( const U16 layerID, GFX::CommandBuffer& bufferInOut)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    RTAttachment* sourceAtt = SceneEnvironmentProbePool::ReflectionTarget()._rt->getAttachment(RTAttachmentType::COLOUR);
    RTAttachment* destinationAtt = SceneEnvironmentProbePool::IrradianceTarget()._rt->getAttachment(RTAttachmentType::COLOUR);

    auto scopeCmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut);
    Util::StringFormatTo( scopeCmd->_scopeName, "Compute Irradiance #{}", layerID);

    GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = s_pipelineCalcIrradiance;

    ImageView destinationView = Get(destinationAtt->texture())->getView( TextureType::TEXTURE_CUBE_ARRAY, { 0u, 1u }, { 0u , ALL_LAYERS });

    GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
    {
        ._targetView = destinationView,
        ._sourceLayout = ImageUsage::SHADER_READ,
        ._targetLayout = ImageUsage::SHADER_WRITE
    });

    auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::COMPUTE );
        Set( binding._data, sourceAtt->texture(), sourceAtt->_descriptor._sampler );
    }
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE );
        Set(binding._data, destinationView, ImageUsage::SHADER_WRITE );
    }

    PushConstantsStruct& fastData = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut)->_fastData;
    fastData.data[0]._vec[0].xyz.set(to_F32(s_IrradianceTextureSize), to_F32(s_IrradianceTextureSize), to_F32(layerID));

    const U32 groupsX = to_U32(std::ceil(s_IrradianceTextureSize / to_F32(8)));
    const U32 groupsY = to_U32(std::ceil(s_IrradianceTextureSize / to_F32(8)));
    auto* const dispatch = GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut );
    dispatch->_workGroupSize = { groupsX, groupsY, 1u };
    dispatch->_issuedCount   = &g_filterResults[layerID]._issued;
    ++g_filterResults[layerID]._expected;

    GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
    {
        ._targetView = destinationView,
        ._sourceLayout = ImageUsage::SHADER_WRITE,
        ._targetLayout = ImageUsage::SHADER_READ
    });

    GFX::ComputeMipMapsCommand computeMipMapsCommand = {};
    computeMipMapsCommand._layerRange = { layerID, 1 };
    computeMipMapsCommand._texture = destinationAtt->texture();
    computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
    GFX::EnqueueCommand(bufferInOut, computeMipMapsCommand);

    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
}

void SceneEnvironmentProbePool::lockProbeList() const noexcept
{
    _probeLock.lock();
}

void SceneEnvironmentProbePool::unlockProbeList() const noexcept
{
    _probeLock.unlock();
}

const EnvironmentProbeList& SceneEnvironmentProbePool::getLocked() const noexcept
{
    return _envProbes;
}

void SceneEnvironmentProbePool::registerProbe(EnvironmentProbeComponent* probe)
{
    DebuggingSkyLight(false);

    LockGuard<SharedMutex> w_lock(_probeLock);

    DIVIDE_ASSERT(_envProbes.size() < U16_MAX - 2u);
    _envProbes.emplace_back(probe);
    probe->poolIndex(to_U16(_envProbes.size() - 1u));
}

void SceneEnvironmentProbePool::unregisterProbe(const EnvironmentProbeComponent* probe)
{
    if (probe != nullptr) {
        LockGuard<SharedMutex> w_lock(_probeLock);
        const U16 removed = probe->poolIndex();
        const auto it = eastl::find( _envProbes.begin(), _envProbes.end(), probe );
        if ( it == _envProbes.end() )
        {
            return;
        }
        _envProbes.erase( it );
        for ( EnvironmentProbeComponent* remaining : _envProbes )
        {
            if ( remaining->poolIndex() > removed )
            {
                remaining->poolIndex( to_U16( remaining->poolIndex() - 1u ) );
            }
        }
    }

    if (probe == _debugProbe)
    {
        _debugProbe = nullptr;
    }
}

namespace
{
    constexpr I16 g_debugViewBase = 10;
}

void SceneEnvironmentProbePool::prepareDebugData()
{
    const bool enableSkyLightDebug = DebuggingSkyLight();
    const bool enableProbeDebugging = _debugProbe != nullptr;
    const I16 skyLightGroupID = g_debugViewBase + SkyProbeLayerIndex();
    const I16 probeID = enableProbeDebugging ? g_debugViewBase + _debugProbe->rtLayerIndex() : -1;

    bool addSkyLightViews = true, addProbeViews = true;
    for (const DebugView_ptr& view : s_debugViews)
    {
        if (view->_groupID == skyLightGroupID)
        {
            addSkyLightViews = false;
            view->_enabled = enableSkyLightDebug;
        }
        else if (enableProbeDebugging && view->_groupID == probeID)
        {
            addProbeViews = false;
            view->_enabled = true;
        }
        else
        {
            view->_enabled = false;
        }
    }

    if (enableSkyLightDebug && addSkyLightViews)
    {
        createDebugView(SkyProbeLayerIndex());
    }
    if (enableProbeDebugging && addProbeViews)
    {
        createDebugView(_debugProbe->rtLayerIndex());
    }
}

void SceneEnvironmentProbePool::createDebugView(const U16 layerIndex)
{
    for (U32 i = 0u; i < 18u; ++i)
    {
        DebugView_ptr& probeView = s_debugViews.emplace_back(std::make_shared<DebugView>(to_I16(I16_MAX - layerIndex - i)));
        probeView->_cycleMips = true;

        if (i > 11)
        {
            probeView->_texture = PrefilteredTarget()._rt->getAttachment(RTAttachmentType::COLOUR)->texture();
            probeView->_sampler = PrefilteredTarget()._rt->getAttachment(RTAttachmentType::COLOUR)->_descriptor._sampler;
        }
        else if (i > 5)
        {
            probeView->_texture = IrradianceTarget()._rt->getAttachment(RTAttachmentType::COLOUR)->texture();
            probeView->_sampler = IrradianceTarget()._rt->getAttachment(RTAttachmentType::COLOUR)->_descriptor._sampler;
        }
        else
        {
            probeView->_texture = ReflectionTarget()._rt->getAttachment(RTAttachmentType::COLOUR)->texture();
            probeView->_sampler = ReflectionTarget()._rt->getAttachment(RTAttachmentType::COLOUR)->_descriptor._sampler;
        }

        probeView->_shader = s_previewShader;
        probeView->_shaderData.set(_ID("layer"), PushConstantType::INT, to_I32(layerIndex));
        probeView->_shaderData.set(_ID("face"), PushConstantType::INT, to_I32(i % 6u));
        if (i > 11)
        {
            Util::StringFormatTo( probeView->_name, "Probe_{}_Filtered_face_{}", layerIndex, i % 6u );
        }
        else if (i > 5) 
        {
            Util::StringFormatTo( probeView->_name, "Probe_{}_Irradiance_face_{}", layerIndex, i % 6u );
        }
        else
        {
            Util::StringFormatTo( probeView->_name, "Probe_{}_Reference_face_{}", layerIndex, i % 6u );
        }

        probeView->_groupID = g_debugViewBase + layerIndex;
        probeView->_enabled = true;
        parentScene().context().gfx().addDebugView(probeView);
    }
}

void SceneEnvironmentProbePool::onNodeUpdated(const SceneGraphNode& node) noexcept
{
    PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

    const BoundingSphere& bSphere = node.get<BoundsComponent>()->getBoundingSphere();
    lockProbeList();
    const EnvironmentProbeList& probes = getLocked();
    for (const auto& probe : probes)
    {
        if (probe->checkCollisionAndQueueUpdate(bSphere))
        {
            NOP();
        }
    }

    unlockProbeList();
    if (node.getNode().type() == SceneNodeType::TYPE_SKY) {
        SkyLightNeedsRefresh(true);
    }
}

void SceneEnvironmentProbePool::OnTimeOfDayChange(const SceneEnvironmentProbePool& probePool) noexcept
{
    PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

    probePool.lockProbeList();
    const EnvironmentProbeList& probes = probePool.getLocked();
    for (const auto& probe : probes)
    {
        if (probe->updateType() != EnvironmentProbeComponent::UpdateType::ONCE)
        {
            probe->dirty(true);
        }
    }
    probePool.unlockProbeList();
    SkyLightNeedsRefresh(true);
}

void SceneEnvironmentProbePool::TrackCapture( RenderPassParams& paramsInOut, const I64 owner ) noexcept
{
    if ( !DIVIDE_ASSERT( g_captureCount < g_captures.size() ) )
    {
        return;
    }
    CaptureResult& result                              = g_captures[g_captureCount++];
    result._owner                                      = owner;
    result._failed                                     = false;
    paramsInOut._targetDescriptorPrePass._bindFailure  = &result._failed;
    paramsInOut._targetDescriptorMainPass._bindFailure = &result._failed;
}

void SceneEnvironmentProbePool::redrawIfContentRevised() noexcept
{
    const U64 frame = GFXDevice::FrameCount();
    if ( g_captureFrame == frame )
    {
        return;
    }
    g_captureFrame = frame;

    const U32 revision = Warmup::GetRevealGate().contentRevision();
    const bool revised = _contentRevision != revision;
    _contentRevision   = revision;
    if ( g_skyFailed || revised )
    {
        g_skyFailed = false;
        SkyLightNeedsRefresh( true );
        if ( revised || _redrawAfterSkyLight )
        {
            // Probe captures are lit by the sky light's filtered result, so the probes wait for its new capture
            _redrawAfterSkyLight = true;
            s_skyLightStale      = true;
        }
    }
    const U16 sky = SkyProbeLayerIndex();
    bool skyFilterFinished = false;
    bool skyFilterRetried  = false;
    for ( U16 layer = 0u; layer < g_filterResults.size(); ++layer )
    {
        FilterResult& result = g_filterResults[layer];
        if ( result._expected != 0u )
        {
            LockGuard<Mutex> guard( s_queueLock );
            s_filters.finishFilter( layer, result );
            if ( layer == sky )
            {
                skyFilterFinished = true;
                skyFilterRetried  = s_filters.pending( sky );
            }
        }
    }
    if ( skyFilterFinished )
    {
        // Probes drawn with a sky light filter that has to run again are drawn again once a retry succeeds.
        // A filter that keeps failing keeps the previous sky light and does not draw the probes again.
        if ( std::exchange( _redrawnWithSkyFilter, false ) && skyFilterRetried )
        {
            _redrawWhenSkyFiltered = true;
        }
        else if ( !skyFilterRetried && std::exchange( _redrawWhenSkyFiltered, false ) )
        {
            _redrawAfterSkyLight = true;
        }
    }

    const size_t count = std::exchange( g_captureCount, 0u );
    bool retry = false;
    for ( size_t i = 0u; i < count && !retry; ++i )
    {
        retry = g_captures[i]._failed;
    }

    bool redrawAll = false;
    if ( _redrawAfterSkyLight && !s_skyLightStale )
    {
        LockGuard<Mutex> guard( s_queueLock );
        // A probe drawn before the revised sky light is filtered would be lit by the capture that is being replaced.
        // Filter results are finished above, so UpdateSkyLight records the next filter step before this frame's probe
        // captures. That step may be the sky's.
        if ( !s_filters.pending( sky ) || s_filters.filtering( sky ) )
        {
            // Nodes inside a probe sample its previous capture, which may also hold skipped draws
            s_filters.retireFiltered();
            _redrawnWithSkyFilter  = s_filters.filtering( sky );
            _redrawWhenSkyFiltered = false;
            _redrawAfterSkyLight   = false;
            redrawAll              = true;
        }
    }
    if ( !retry && !redrawAll )
    {
        return;
    }
    lockProbeList();
    for ( const auto& probe : getLocked() )
    {
        if ( redrawAll )
        {
            probe->dirty( true );
        }
        for ( size_t i = 0u; i < count; ++i )
        {
            if ( g_captures[i]._owner == probe->getGUID() && g_captures[i]._failed )
            {
                probe->dirty( true );
                break;
            }
        }
    }
    unlockProbeList();
}

bool SceneEnvironmentProbePool::DebuggingSkyLight() noexcept
{
    return s_debuggingSkyLight;
}

void SceneEnvironmentProbePool::DebuggingSkyLight(const bool state) noexcept
{
    s_debuggingSkyLight = state;
}

bool SceneEnvironmentProbePool::SkyLightNeedsRefresh() noexcept
{
    return s_skyLightNeedsRefresh || s_AlwaysRefreshSkyLight;
}

U32 SceneEnvironmentProbePool::SkyLightRevision() noexcept
{
    return s_skyLightRevision;
}

void SceneEnvironmentProbePool::SkyLightNeedsRefresh(const bool state) noexcept
{
    s_skyLightNeedsRefresh = state;
}

bool SceneEnvironmentProbePool::IsSkyLightCapture( const RenderStagePass stagePass ) noexcept
{
    return stagePass._stage == RenderStage::REFLECTION &&
           stagePass._variant == static_cast<RenderStagePass::VariantType>(ReflectorType::CUBE) &&
           stagePass._index == SkyProbeLayerIndex();
}

U16 SceneEnvironmentProbePool::SkyProbeLayerIndex() noexcept
{
    return Config::MAX_REFLECTIVE_PROBES_PER_PASS;
}
} //namespace Divide
