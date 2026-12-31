// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Renderer.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Configuration.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/RenderPass/Headers/PlanarReflectionFilter.h"
#include "Rendering/Lighting/Headers/ClusteredLighting.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Decals/Headers/DecalTypes.h"

#include "Managers/Headers/ProjectManager.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide {

    namespace
    {
        constexpr bool g_rebuildLightGridEachFrame = false;
    }

Renderer::Renderer(PlatformContext& context, std::atomic_uint& loadTasks)
    : PlatformContextComponent(context)
{
    const Configuration& config = context.config();
    constexpr U32 numClusters = to_U32(Config::Lighting::ClusteredForward::CLUSTERS_X) * 
                                       Config::Lighting::ClusteredForward::CLUSTERS_Y *
                                       Config::Lighting::ClusteredForward::CLUSTERS_Z;

    ShaderModuleDescriptor computeDescriptor = {};
    computeDescriptor._moduleType = ShaderType::COMPUTE;

    {
        computeDescriptor._sourceFile = "lightCull.glsl";
        ShaderProgramDescriptor cullDescritpor = {};
        cullDescritpor._modules.push_back(computeDescriptor);

        ResourceDescriptor<ShaderProgram> cullShaderDesc("lightCull", cullDescritpor );
        cullShaderDesc.waitForReady(false);
        _lightCullComputeShader = CreateResource(cullShaderDesc, loadTasks);

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._shaderProgramHandle = _lightCullComputeShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        _lightCullPipelineCmd._pipeline = _context.gfx().newPipeline(pipelineDescriptor);
    }
    {
        ShaderProgramDescriptor cullDescritpor = {};
        computeDescriptor._variant = "ResetCounter";
        cullDescritpor._modules.push_back(computeDescriptor);

        ResourceDescriptor<ShaderProgram> cullShaderDesc("lightCounterReset", cullDescritpor );
        cullShaderDesc.waitForReady(false);
        _lightCounterResetComputeShader = CreateResource(cullShaderDesc, loadTasks);

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._shaderProgramHandle = _lightCounterResetComputeShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        _lightResetCounterPipelineCmd._pipeline = _context.gfx().newPipeline(pipelineDescriptor);
    }
    _decalsPerCluster = config.rendering.decals.enabled ? to_U32( config.rendering.decals.decalsPerCluster ) : 0u;
    if ( _decalsPerCluster > 0u )
    {
        ShaderProgramDescriptor cullDescriptor = {};
        computeDescriptor._variant = "Decals";
        cullDescriptor._modules.push_back( computeDescriptor );

        _decalCullComputeShader = CreateResource( ResourceDescriptor<ShaderProgram>( "decalCull", cullDescriptor ) );

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._shaderProgramHandle = _decalCullComputeShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        _decalCullPipelineCmd._pipeline = _context.gfx().newPipeline( pipelineDescriptor );
    }
    {
        computeDescriptor._sourceFile = "lightBuildClusteredAABBs.glsl";
        computeDescriptor._variant = "";
        ShaderProgramDescriptor buildDescritpor = {};
        buildDescritpor._modules.push_back(computeDescriptor);
        buildDescritpor._globalDefines.emplace_back( "inverseProjectionMatrix PushData0" );
        buildDescritpor._globalDefines.emplace_back( "viewport ivec4(PushData1[0])" );
        buildDescritpor._globalDefines.emplace_back( "_zPlanes PushData1[1].xy" );
        ResourceDescriptor<ShaderProgram> buildShaderDesc( "lightBuildClusteredAABBs", buildDescritpor );
        buildShaderDesc.waitForReady( false );
        _lightBuildClusteredAABBsComputeShader = CreateResource( buildShaderDesc, loadTasks );

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._shaderProgramHandle = _lightBuildClusteredAABBsComputeShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        _lightBuildClusteredAABBsPipelineCmd._pipeline = _context.gfx().newPipeline(pipelineDescriptor);
    }
  
    ShaderBufferDescriptor bufferDescriptor = {};
    bufferDescriptor._ringBufferLength = 1;
    bufferDescriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
    bufferDescriptor._updateFrequency = BufferUpdateFrequency::ONCE;

    { //Light Index Buffer, followed by one decal slice per cluster in the stages that receive decals
        const U32 totalLights = numClusters * to_U32(config.rendering.numLightsPerCluster);
        const U32 decalStride = _decalsPerCluster > 0u ? _decalsPerCluster + 2u * Config::Decals::SUBTILES_PER_AXIS : 0u;
        bufferDescriptor._elementSize = sizeof( U32 );
        for ( U8 i = 0u; i < to_base( RenderStage::COUNT ) - 1; ++i )
        {
            const bool decalSlices = Decals::StageHasDecalSlices( static_cast<RenderStage>( i ) );
            bufferDescriptor._elementCount = totalLights + ( decalSlices ? numClusters * decalStride : 0u );
            Util::StringFormatTo( bufferDescriptor._name, "LIGHT_INDEX_SSBO_{}", TypeUtil::RenderStageToString(static_cast<RenderStage>(i)));
            _lightDataPerStage[i]._lightIndexBuffer = _context.gfx().newShaderBuffer(bufferDescriptor);
        }
    }
    { // Cluster AABBs
        bufferDescriptor._elementCount = numClusters;
        bufferDescriptor._elementSize = 2 * (4 * sizeof(F32));
        for (U8 i = 0u; i < to_base(RenderStage::COUNT) - 1; ++i) {
            Util::StringFormatTo( bufferDescriptor._name, "GLOBAL_CLUSTER_AABB_SSBO_{}", TypeUtil::RenderStageToString(static_cast<RenderStage>(i)));
            _lightDataPerStage[i]._lightClusterAABBsBuffer = _context.gfx().newShaderBuffer(bufferDescriptor);
        }
    }
    { // Light Grid Buffer
        bufferDescriptor._elementCount = numClusters;
        bufferDescriptor._elementSize = sizeof(uint4);
        for (U8 i = 0u; i < to_base(RenderStage::COUNT) - 1; ++i) {
            Util::StringFormatTo( bufferDescriptor._name, "LIGHT_GRID_SSBO_{}", TypeUtil::RenderStageToString(static_cast<RenderStage>(i)));
            _lightDataPerStage[i]._lightGridBuffer = _context.gfx().newShaderBuffer(bufferDescriptor);
        }
    }

    { // Global Index Count
        bufferDescriptor._elementCount = 1u;
        bufferDescriptor._elementSize =  sizeof(uint4);
        for (U8 i = 0u; i < to_base(RenderStage::COUNT) - 1; ++i) {
            Util::StringFormatTo( bufferDescriptor._name, "GLOBAL_INDEX_COUNT_SSBO_{}", TypeUtil::RenderStageToString(static_cast<RenderStage>(i)));
            _lightDataPerStage[i]._globalIndexCountBuffer = _context.gfx().newShaderBuffer(bufferDescriptor);
        }
    }

    _planarReflectionFilter = std::make_unique<PlanarReflectionFilter>( _context.gfx(), loadTasks );
    _postFX = std::make_unique<PostFX>(context);

    if (config.rendering.postFX.postAA.qualityLevel > 0) {
        _postFX->pushFilter(FilterType::FILTER_SS_ANTIALIASING);
    }
    if (config.rendering.postFX.ssr.enabled) {
        _postFX->pushFilter(FilterType::FILTER_SS_REFLECTIONS);
    }
    if (config.rendering.postFX.ssao.enable) {
        _postFX->pushFilter(FilterType::FILTER_SS_AMBIENT_OCCLUSION);
    }
    if (config.rendering.postFX.screenSpaceShadows.enabled) {
        _postFX->pushFilter(FilterType::FILTER_SS_SHADOWS);
    }
    if (config.rendering.postFX.heatHaze.enabled) {
        _postFX->pushFilter(FilterType::FILTER_HEAT_HAZE);
    }
    if (config.rendering.postFX.volumetricScattering.enabled) {
        _postFX->pushFilter(FilterType::FILTER_VOLUMETRIC_SCATTERING);
    }
    if (config.rendering.postFX.dof.enabled) {
        _postFX->pushFilter(FilterType::FILTER_DEPTH_OF_FIELD);
    }
    if (config.rendering.postFX.motionBlur.enablePerObject) {
        _postFX->pushFilter(FilterType::FILTER_MOTION_BLUR);
    }
    if (config.rendering.postFX.bloom.enabled) {
        _postFX->pushFilter(FilterType::FILTER_BLOOM);
    }
    if (config.rendering.postFX.godRays.enabled) {
        _postFX->pushFilter(FilterType::FILTER_GOD_RAYS);
    }

    WAIT_FOR_CONDITION(_lightCullPipelineCmd._pipeline != nullptr);
    WAIT_FOR_CONDITION(_lightBuildClusteredAABBsPipelineCmd._pipeline != nullptr);
}

Renderer::~Renderer()
{
    DestroyResource( _lightCullComputeShader );
    DestroyResource( _lightCounterResetComputeShader );
    DestroyResource( _lightBuildClusteredAABBsComputeShader );
    DestroyResource( _decalCullComputeShader );
}

void Renderer::prepareLighting(const RenderStage stage,
                               const Rect<I32>& viewport,
                               const CameraSnapshot& cameraSnapshot,
                               const LightDataBinding& lightData,
                               GFX::CommandBuffer& bufferInOut,
                               const bool independentView)
{
    if (stage == RenderStage::SHADOW) {
        // Nothing to do in the shadow pass
        return;
    }

    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    if ( lightData._lights == nullptr || lightData._scene == nullptr )
    {
        DIVIDE_UNEXPECTED_CALL_MSG( "Lighting requires a prepared view light snapshot" );
    }

    if ( !DIVIDE_ASSERT( ClusteredLighting::IsValidClusterDepthRange( cameraSnapshot._zPlanes.min, cameraSnapshot._zPlanes.max ),
                         "Renderer::prepareLighting: clustered lighting requires finite camera planes with 0 < zNear < zFar" ) )
    {
        return;
    }

    GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut)->_scopeName = "Renderer Cull Lights";
    {
        PerRenderStageData& data = _lightDataPerStage[to_base(stage)];
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );

            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::LIGHT_SCENE, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
                Set(binding._data, lightData._scene, {0u, 1u});
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::LIGHT_NORMAL, ShaderStageVisibility::VERTEX_FRAGMENT_COMPUTE );
                Set(binding._data, lightData._lights);
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::LIGHT_INDICES, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
                Set(binding._data, data._lightIndexBuffer.get() );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::LIGHT_GRID, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
                Set(binding._data, data._lightGridBuffer.get() );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::LIGHT_CLUSTER_AABB, ShaderStageVisibility::COMPUTE );
                Set(binding._data, data._lightClusterAABBsBuffer.get() );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::LIGHT_GLOBAL_INDEX_COUNT, ShaderStageVisibility::COMPUTE );
                Set(binding._data, data._globalIndexCountBuffer.get() );
            }
        }
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
            cmd->_usage = DescriptorSetUsage::PER_DRAW;
        }

        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Renderer Reset Global Index Count";

            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_READ_TO_GPU_WRITE,
                ._buffer = data._globalIndexCountBuffer->getBufferImpl()
            });
            GFX::EnqueueCommand( bufferInOut, _lightResetCounterPipelineCmd );
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize = { 1u, 1u, 1u };
            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE,
                ._buffer = data._globalIndexCountBuffer->getBufferImpl()
            });

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }

        // Always capture the current inputs so a forced rebuild never dispatches with stale (or never-initialised) grid data.
        PerRenderStageData::GridBuildData tempData;
        tempData._invProjectionMatrix = cameraSnapshot._invProjectionMatrix;
        tempData._viewport = viewport;
        tempData._zPlanes = cameraSnapshot._zPlanes;

        bool needRebuild;
        {
            LockGuard<Mutex> lock( data._recordLock );
            needRebuild = independentView || data._invalidated || g_rebuildLightGridEachFrame || data._gridData != tempData;
            data._gridData = tempData;
            // Parallel completion order is not GPU order. Every independent view rebuilds its inputs.
            data._invalidated = independentView;
        }

        if ( needRebuild )
        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Renderer Rebuild Light Grid";

            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_READ_TO_GPU_WRITE,
                ._buffer = data._lightClusterAABBsBuffer->getBufferImpl()
            });

            GFX::EnqueueCommand(bufferInOut, _lightBuildClusteredAABBsPipelineCmd);
            PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pushConstants.data[0] = tempData._invProjectionMatrix;
            pushConstants.data[1]._vec[0] = tempData._viewport;
            pushConstants.data[1]._vec[1].xy = tempData._zPlanes;
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(bufferInOut)->_workGroupSize =
            { 
                Config::Lighting::ClusteredForward::CLUSTERS_X,
                Config::Lighting::ClusteredForward::CLUSTERS_Y,
                Config::Lighting::ClusteredForward::CLUSTERS_Z
            };

            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
                ._buffer = data._lightClusterAABBsBuffer->getBufferImpl()
            });

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }


        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
        {
            ._range = { 0u, U32_MAX },
            ._type = BufferSyncUsage::GPU_READ_TO_GPU_WRITE,
            ._buffer = data._lightGridBuffer->getBufferImpl()
        });

        GFX::EnqueueCommand(bufferInOut, _lightCullPipelineCmd);
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(bufferInOut)->_workGroupSize =
        {
            Config::Lighting::ClusteredForward::CLUSTERS_X / Config::Lighting::ClusteredForward::CLUSTERS_X_THREADS,
            Config::Lighting::ClusteredForward::CLUSTERS_Y / Config::Lighting::ClusteredForward::CLUSTERS_Y_THREADS,
            Config::Lighting::ClusteredForward::CLUSTERS_Z / Config::Lighting::ClusteredForward::CLUSTERS_Z_THREADS
        };

        if ( lightData._decals != nullptr && lightData._decalCount > 0u && _decalsPerCluster > 0u && Decals::StageHasDecalSlices( stage ) )
        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Renderer Cull Decals";

            auto memCmd = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut );
            memCmd->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE,
                ._buffer = data._lightGridBuffer->getBufferImpl()
            });
            memCmd->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE,
                ._buffer = data._lightIndexBuffer->getBufferImpl()
            });

            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::SSBO_0, ShaderStageVisibility::COMPUTE );
                Set( binding._data, lightData._decals, { 0u, lightData._decalCount } );
            }

            GFX::EnqueueCommand( bufferInOut, _decalCullPipelineCmd );
            PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pushConstants.data[0] = cameraSnapshot._invViewMatrix;
            pushConstants.data[1]._vec[0].x = to_F32( lightData._decalCount );
            pushConstants.data[1]._vec[1]   = viewport;
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
            {
                Config::Lighting::ClusteredForward::CLUSTERS_X / Config::Lighting::ClusteredForward::CLUSTERS_X_THREADS,
                Config::Lighting::ClusteredForward::CLUSTERS_Y / Config::Lighting::ClusteredForward::CLUSTERS_Y_THREADS,
                Config::Lighting::ClusteredForward::CLUSTERS_Z / Config::Lighting::ClusteredForward::CLUSTERS_Z_THREADS
            };

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }

        {
            auto memCmd = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut );
            memCmd->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
                ._buffer = data._lightGridBuffer->getBufferImpl()
            }); 
            memCmd->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
                ._buffer = data._lightIndexBuffer->getBufferImpl()
            });
            memCmd->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
                ._buffer = data._globalIndexCountBuffer->getBufferImpl()
            }); 
        }
    }

    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
}

void Renderer::idle(const U64 deltaTimeUSGame) const
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    _planarReflectionFilter->allocateRequestedTargets();
    _postFX->idle(_context.config(), deltaTimeUSGame);
}

void Renderer::updateResolution(const U16 newWidth, const U16 newHeight) const {
    _postFX->updateResolution(newWidth, newHeight);
}

[[nodiscard]] bool Renderer::PerRenderStageData::GridBuildData::operator!=( const Renderer::PerRenderStageData::GridBuildData& other ) const noexcept
{
    return _zPlanes != other._zPlanes ||
           _viewport != other._viewport ||
           _invProjectionMatrix != other._invProjectionMatrix;
}

} //namespace Divide
