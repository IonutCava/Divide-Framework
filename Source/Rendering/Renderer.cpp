// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Renderer.h"
#include "Headers/GIPrototype.h"

#include "Core/Headers/Kernel.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Rendering/PostFX/Headers/PostFX.h"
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
        U32 ScreenMode()
        {
            static const U32 mode = RenderSmokeTest::Enabled() ? GIPrototype::Setting( "DVD_GI_SCREEN", 0u ) : 0u;
            return (mode >= 7u && mode <= 9u) || mode <= 3u ? mode : 0u;
        }

        U32 ScreenBase()
        {
            static const U32 base = GIPrototype::Tier() ? GIPrototype::ProbeBufferElements() : 2u;
            return base;
        }

        U32 ScreenPixels()
        {
            static const U32 pixels = GIPrototype::Setting( "DVD_GI_1440", 0u ) ? 1280u * 720u : 960u * 540u;
            return pixels;
        }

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
    if ( GIPrototype::Tier() )
    {
        ShaderProgramDescriptor program{};
        if ( GIPrototype::Setting( "DVD_GI_FIXED", 0u ) )
        {
            program._globalDefines.emplace_back( "GI_FIXED_GRID" );
        }
        if ( GIPrototype::Setting( "DVD_GI_WALL_TEST", 0u ) )
        {
            program._globalDefines.emplace_back( "GI_WINDOW_HEMISPHERE" );
        }
        computeDescriptor._sourceFile = "giPrototype.glsl";
        computeDescriptor._variant = "";
        program._modules.push_back( computeDescriptor );
        _giShader = CreateResource( ResourceDescriptor<ShaderProgram>( "GIPrototype", program ) );
        PipelineDescriptor descriptor{};
        descriptor._shaderProgramHandle = _giShader;
        descriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        _giPipeline._pipeline = _context.gfx().newPipeline( descriptor );
        computeDescriptor._sourceFile = "lightCull.glsl";
    }
    for ( U32 pass = 1u; pass <= 3u; ++pass )
    {
        if ( ScreenMode() < 8u && ScreenMode() != pass && !( ScreenMode() == 7u && pass < 3u ) )
        {
            continue;
        }
        ShaderProgramDescriptor program{};
        if ( pass & 1u ) program._globalDefines.emplace_back( "SCREEN_INDIRECT" );
        if ( pass & 2u ) program._globalDefines.emplace_back( "SCREEN_CONTACT" );
        computeDescriptor._sourceFile = "giScreenPrototype.glsl";
        computeDescriptor._variant = "";
        program._modules.push_back( computeDescriptor );
        auto& shader = _screenShaders[pass - 1u];
        const char* name = pass == 1u ? "ScreenBounce" : pass == 2u ? "ScreenContact" : "ScreenBoth";
        shader = CreateResource( ResourceDescriptor<ShaderProgram>( name, program ) );
        PipelineDescriptor descriptor{};
        descriptor._shaderProgramHandle = shader;
        descriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
        _screenPipelines[pass - 1u]._pipeline = _context.gfx().newPipeline( descriptor );
        computeDescriptor._sourceFile = "lightCull.glsl";
        Console::printfn( "[GI] screen={} mode={} bytes={}", name, ScreenMode(), (ScreenPixels()+1u)*sizeof(uint4) );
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
        bufferDescriptor._elementSize = sizeof(U32);
        for (U8 i = 0u; i < to_base(RenderStage::COUNT) - 1; ++i) {
            const bool decalSlices = Decals::StageHasDecalSlices( static_cast<RenderStage>(i) );
            bufferDescriptor._elementCount = totalLights + (decalSlices ? numClusters * _decalsPerCluster : 0u);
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
            bufferDescriptor._elementCount = numClusters + ( i == to_U8( RenderStage::DISPLAY ) && GIPrototype::Tier() ? GIPrototype::ProbeBufferElements() : 2u );
            if ( i == to_U8( RenderStage::DISPLAY ) && ScreenMode() )
            {
                bufferDescriptor._elementCount += ScreenPixels() + 1u;
            }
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
    for ( auto& shader : _screenShaders ) DestroyResource( shader );
    DestroyResource( _giShader );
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
            cmd->_usage = DescriptorSetUsage::PER_PASS;

            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 8u, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
                Set(binding._data, lightData._scene, {0u, 1u});
            }
            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 9u, ShaderStageVisibility::VERTEX_FRAGMENT_COMPUTE );
                Set(binding._data, lightData._lights);
            }
            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 10u, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
                Set(binding._data, data._lightIndexBuffer.get() );
            }
            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 11u, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
                Set(binding._data, data._lightGridBuffer.get() );
            }
            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 12u, ShaderStageVisibility::COMPUTE );
                Set(binding._data, data._lightClusterAABBsBuffer.get() );
            }
            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 13u, ShaderStageVisibility::COMPUTE );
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
                cmd->_usage = DescriptorSetUsage::PER_DRAW;
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 13u, ShaderStageVisibility::COMPUTE );
                Set( binding._data, lightData._decals, { 0u, lightData._decalCount } );
            }

            GFX::EnqueueCommand( bufferInOut, _decalCullPipelineCmd );
            PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pushConstants.data[0] = cameraSnapshot._invViewMatrix;
            pushConstants.data[1]._vec[0].x = to_F32( lightData._decalCount );
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
            {
                Config::Lighting::ClusteredForward::CLUSTERS_X / Config::Lighting::ClusteredForward::CLUSTERS_X_THREADS,
                Config::Lighting::ClusteredForward::CLUSTERS_Y / Config::Lighting::ClusteredForward::CLUSTERS_Y_THREADS,
                Config::Lighting::ClusteredForward::CLUSTERS_Z / Config::Lighting::ClusteredForward::CLUSTERS_Z_THREADS
            };

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }

        if ( stage == RenderStage::DISPLAY && !independentView && GIPrototype::Tier() &&
             RenderSmokeTest::SceneReady() && GIPrototype::Data().ready.load() )
        {
            auto& world = GIPrototype::Data();
            const auto& scene = RenderSmokeTest::Scene();
            const bool war = scene == "WarScene";
            const U32 style = war ? 1u : scene == "GIGreybox" ? 2u : scene == "GICity" ? 3u : 0u;
            if ( !_giField )
            {
                Time::ProfileTimer timer;
                timer.start();
                auto& cells = world.cells;
                if ( war ) world.terrain();
                ShaderBufferDescriptor desc{};
                desc._name = "Prototype triangles";
                desc._usageType = BufferUsageType::UNBOUND_BUFFER;
                desc._updateFrequency = BufferUpdateFrequency::ONCE;
                desc._elementSize = sizeof(U32);
                desc._elementCount = to_U32( cells.size() );
                desc._initialData = { cells.data(), cells.size() * sizeof(U32) };
                _giField = _context.gfx().newShaderBuffer( desc );
                timer.stop();
                Console::printfn( "[GI] tier={} triangles={} resident={} composeUploadMS={}", GIPrototype::Tier(), world.triangles, cells.size()*4 + GIPrototype::ProbeBufferElements()*sizeof(uint4), Time::MicrosecondsToMilliseconds<F32>(timer.get()) );
            }
            Time::ProfileTimer submission;
            submission.start();
            const auto barrier = [&]()
            {
                GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
                {
                    ._range = { 0u, U32_MAX },
                    ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE,
                    ._buffer = data._lightGridBuffer->getBufferImpl()
                });
            };
            barrier();
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut)->_scopeName = "GI Capture";
            auto bind = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            bind->_usage = DescriptorSetUsage::PER_DRAW;
            Set( AddBinding( bind->_set, 13u, ShaderStageVisibility::COMPUTE )._data, _giField.get() );
            GFX::EnqueueCommand( bufferInOut, _giPipeline );
            auto& pc = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pc.data[0] = cameraSnapshot._invViewMatrix;
            const float3 eye = GIPrototype::Setting( "DVD_GI_FIXED", 0u ) ? float3{ 0.f, 55.f, 105.f } : cameraSnapshot._eye;
            pc.data[1]._vec[0].set( eye, to_F32( _giStep++ ) );
            pc.data[1]._vec[1].set( to_F32( world.triangles ), 0.f, to_F32(style), to_F32(GIPrototype::Grid()) );
            // Receiver visibility and history smoothing share depth traces, but can be isolated.
            const U32 options = (GIPrototype::Setting( "DVD_GI_VIS", 1u ) ? 1u : 0u) |
                                (GIPrototype::Setting( "DVD_GI_SPATIAL", 1u ) ? 2u : 0u) |
                                (GIPrototype::Setting( "DVD_GI_EMISSION", 1u ) ? 4u : 0u) |
                                (GIPrototype::Setting( "DVD_GI_SKY", 1u ) ? 8u : 0u) |
                                (GIPrototype::Setting( "DVD_GI_NEUTRAL", 0u ) ? 16u : 0u);
            pc.data[1]._vec[2].set( to_F32( GIPrototype::Setting( "DVD_GI_RAYS", 4u * GIPrototype::Tier() ) ), to_F32( GIPrototype::Setting( "DVD_GI_BOUNCE", 1u ) ), to_F32( options ), 0.f );
            // The greybox crown is a solid mesh in the scene and reference.
            pc.data[1]._vec[3].set( to_F32( GIPrototype::Setting( "DVD_GI_OPAQUE", style == 2u ? 1u : 0u ) ),
                                    to_F32( GIPrototype::Setting( "DVD_GI_NO_SUN", 0u ) ),
                                    to_F32( GIPrototype::Setting( "DVD_GI_NEAREST", 0u ) ),
                                    to_F32( GIPrototype::Setting( "DVD_GI_PERIOD", 1u ) ) );
            const auto params = pc;
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(bufferInOut)->_workGroupSize = { GIPrototype::Count(), 1u, 1u };
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
            const auto dispatch = [&]( const F32 phase, const U32 groups )
            {
                barrier();
                auto& next = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
                next = params;
                next.data[1]._vec[1].y = phase;
                GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>(bufferInOut)->_workGroupSize = { groups, 1u, 1u };
            };
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut)->_scopeName = "GI Shadow";
            dispatch( 1.f, 4096u );
            dispatch( 2.f, std::max(1u,world.triangles) );
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut)->_scopeName = "GI Relight";
            dispatch( 3.f, GIPrototype::Count()/64u );
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
            submission.stop();
            if ( RenderSmokeTest::GPUScopeTimingsRequested() )
            {
                Console::printfn("[GI] step={} submitUS={}",_giStep-1,submission.get());
            }
        }

        if ( stage == RenderStage::DISPLAY && !independentView && ScreenMode() && RenderSmokeTest::SceneReady() )
        {
            // Static tracks only. Timings use the GI step, captures the presented-frame clock.
            constexpr std::array modes = { 0u, 1u, 2u, 3u, 7u };
            const U32 present = RenderSmokeTest::PresentCount();
            const U32 step = _giStep ? _giStep - 1u : present;
            const U32 mode = ScreenMode() == 8u ? modes[(step / 144u) % modes.size()] :
                             ScreenMode() == 9u ? modes[(present / 60u) % modes.size()] : ScreenMode();
            static const U32 isolate = GIPrototype::Setting( "DVD_GI_CONTACT_ID", 0u );
            static const U32 debugView = GIPrototype::Setting( "DVD_GI_SCREEN_DEBUG", 0u );
            auto& gfx = _context.gfx();
            auto& pool = gfx.renderTargetPool();
            auto* screen = pool.getRenderTarget( RenderTargetNames::SCREEN );
            const U32 width = (screen->getWidth() + 1u) / 2u;
            const U32 height = (screen->getHeight() + 1u) / 2u;
            const auto dispatchScreen = [&]( const U32 pass )
            {
                GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName =
                    pass == 1u ? "GI ScreenBounce" : pass == 2u ? "GI ScreenContact" : "GI ScreenBoth";
                GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
                {
                    ._range = { 0u, U32_MAX },
                    ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE,
                    ._buffer = data._lightGridBuffer->getBufferImpl()
                });
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                cmd->_usage = DescriptorSetUsage::PER_DRAW;
                const auto bindTexture = [&]( const U8 slot, const RTAttachment* attachment )
                {
                    Set( AddBinding( cmd->_set, slot, ShaderStageVisibility::COMPUTE )._data, attachment->texture(), attachment->_descriptor._sampler );
                };
                bindTexture( 0u, screen->getAttachment( RTAttachmentType::DEPTH ) );
                bindTexture( 1u, gfx.displayNormalsAttachment() );
                if ( pass & 1u )
                {
                    bindTexture( 2u, pool.getRenderTarget( RenderTargetNames::SCREEN_PREV[0] )->getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO ) );
                    bindTexture( 3u, pool.getRenderTarget( RenderTargetNames::PREVIOUS_DEPTH[0] )->getAttachment( RTAttachmentType::COLOUR ) );
                }
                GFX::EnqueueCommand( bufferInOut, _screenPipelines[pass - 1u] );
                auto& pc = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
                const auto& projection = cameraSnapshot._projectionMatrix._vec;
                if ( pass & 1u )
                {
                    mat4<F32>::Multiply( gfx.previousFrameData( 0u )._previousViewProjectionMatrix, cameraSnapshot._invViewMatrix, pc.data[0] );
                }
                pc.data[1]._vec[0].set( projection[0].x, projection[1].y, projection[2].z, projection[3].z );
                pc.data[1]._vec[1].set( to_F32( ScreenBase() ), to_F32( mode ), (pass & 1u) && gfx.previousDepthHistoryValid( 0u ) ? 1.f : 0.f,
                                        to_F32( isolate == 99u ? (present / 10u) % 8u : isolate ) );
                pc.data[1]._vec[2].set( to_F32( debugView ), 0.f, 0.f, 0.f );
                GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize = { (width + 7u)/8u, (height + 7u)/8u, 1u };
                GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
            };
            if ( mode && width * height <= ScreenPixels() )
            {
                if ( mode == 7u )
                {
                    dispatchScreen( 1u );
                    dispatchScreen( 2u );
                }
                else
                {
                    dispatchScreen( mode );
                }
            }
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
