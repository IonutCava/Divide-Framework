// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/RenderPassManager.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Headers/ThreadPoolSizing.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Systems/Headers/AnimationSystem.h"
#include "Editor/Headers/Editor.h"
#include "Environment/Sky/Headers/Sky.h"

#include "GUI/Headers/GUI.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Geometry/Material/Headers/Material.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/CommandBufferPool.h"
#include "Platform/Video/Headers/PlanarTargets.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/RenderPass/Headers/RenderQueue.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/Decals/Headers/DecalPool.h"
#include "Rendering/Headers/SkinPalettePass.h"
#include "Rendering/Headers/SkinnedVertexPool.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraAnimator.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

namespace Divide {

static_assert( ThreadPoolSizing::RENDER_WORKERS >= to_base( RenderStage::COUNT ) + RenderViewSchedule::LANE_COUNT - 1u,
               "Too few render workers for every stage task and the extra recording lanes of one stage" );

struct RenderPassManager::ViewRecording
{
    CameraSnapshot _camera;
    Frustum _frustum;
    RenderPassParams _params;
    LightDataBinding _lightData;
    GFX::CommandBuffer _commands;
    GFX::MemoryBarrierCommand _memory;
    size_t _position = 0u;
    bool* _pendingShaderOut = nullptr;
    bool* _dynamicNodesOut = nullptr;
    U32 _commandCount = 0u;
    U32 _nodeCount = 0u;
    bool _pendingShader = false;
    bool _dynamicNodes = false;
};

void SetDefaultDrawDescriptor( RenderPassParams& params )
{
    params._clearDescriptorPrePass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
    params._targetDescriptorMainPass._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
    params._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::WHITE, true };
}

RenderPassManager::RenderPassManager(Kernel& parent, GFXDevice& context)
    : KernelComponent(parent)
    , _context(context)
    , _renderPassTimer(&Time::ADD_TIMER("Render Passes"))
    , _buildCommandBufferTimer(&Time::ADD_TIMER("Build Command Buffers"))
    , _processGUIDisplayTimer(&Time::ADD_TIMER("Process GUI [Flush Display]"))
    , _processGUISceneTimer(&Time::ADD_TIMER("Process GUI [Scene]"))
    , _flushCommandBufferTimer(&Time::ADD_TIMER("Flush Command Buffers"))
    , _postFxRenderTimer(&Time::ADD_TIMER("PostFX Timer"))
    , _blitToDisplayTimer(&Time::ADD_TIMER("Flush To Display Timer"))
{
    _flushCommandBufferTimer->addChildTimer(*_buildCommandBufferTimer);

    for (U8 i = 0u; i < to_base(RenderStage::COUNT); ++i)
    {
        _processCommandBufferTimer[i] = &Time::ADD_TIMER( Util::StringFormat( "Process Command Buffers [ {} ]", TypeUtil::RenderStageToString( static_cast<RenderStage>(i) ) ).c_str());
        _flushCommandBufferTimer->addChildTimer(*_processCommandBufferTimer[i]);
    }

    _flushCommandBufferTimer->addChildTimer(*_processGUIDisplayTimer);
    _flushCommandBufferTimer->addChildTimer(*_processGUISceneTimer);
    _flushCommandBufferTimer->addChildTimer(*_blitToDisplayTimer);
}

RenderPassManager::~RenderPassManager()
{
    for ( Handle<ShaderProgram>& shader : _oitCompositionShaders )
    {
        DestroyResource( shader );
    }
    DestroyResource( _gbufferResolveShader );
    DestroyResource( _highlightFillShader );

    for ( Time::ProfileTimer* timer : _processCommandBufferTimer )
    {
        Time::ProfileTimer::removeTimer( *timer );
    }

    for ( Time::ProfileTimer* timer : { _renderPassTimer,
                                        _buildCommandBufferTimer,
                                        _processGUIDisplayTimer,
                                        _processGUISceneTimer,
                                        _flushCommandBufferTimer,
                                        _postFxRenderTimer,
                                        _blitToDisplayTimer } )
    {
        Time::ProfileTimer::removeTimer( *timer );
    }
}

void RenderPassManager::postInit()
{
    const ShaderModuleDescriptor vertModule{ ShaderType::VERTEX, "baseVertexShaders.glsl", "FullScreenQuad" };
    {
        const ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "OITComposition.glsl" };

        for ( const bool writeNormals : { false, true } )
        {
            for ( const bool useMSAA : { false, true } )
            {
                ShaderProgramDescriptor shaderDescriptor = {};
                shaderDescriptor._modules.push_back( vertModule );
                shaderDescriptor._modules.push_back( fragModule );
                if ( !writeNormals )
                {
                    shaderDescriptor._modules.back()._defines.emplace_back( "OIT_COLOUR_ONLY" );
                }
                if ( useMSAA )
                {
                    shaderDescriptor._modules.back()._defines.emplace_back( "USE_MSAA_TARGET" );
                }

                const auto variant = RenderPassExecutor::SelectOITCompositionVariant( writeNormals, useMSAA );
                ResourceDescriptor<ShaderProgram> shaderResDesc(
                    Util::StringFormat( "OITComposition{}{}", writeNormals ? "" : "ColourOnly", useMSAA ? "MS" : "" ),
                    shaderDescriptor );
                _oitCompositionShaders[to_base( variant )] = CreateResource( shaderResDesc );
            }
        }
    }
    {
        ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "display.glsl", "ResolveGBuffer"};

        ResourceDescriptor<ShaderProgram> shaderResolveDesc("GBufferResolveShader");
        ShaderProgramDescriptor& shaderDescriptor = shaderResolveDesc._propertyDescriptor;
        shaderDescriptor._modules.push_back(vertModule);
        shaderDescriptor._modules.push_back(fragModule);

        _gbufferResolveShader = CreateResource(shaderResolveDesc);
    }
    {
        ResourceDescriptor<ShaderProgram> highlightFillDesc( "HighlightFillShader" );
        ShaderProgramDescriptor& shaderDescriptor = highlightFillDesc._propertyDescriptor;
        shaderDescriptor._modules.push_back( vertModule );
        shaderDescriptor._modules.emplace_back( ShaderType::FRAGMENT, "display.glsl", "HighlightFill" );

        _highlightFillShader = CreateResource( highlightFillDesc );
    }

    _skinPalettes    = std::make_unique<SkinPalettePass>( _context );
    _skinnedVertices = std::make_unique<SkinnedVertexPool>( _context );

    RenderPassExecutor::PostInit( _context, _oitCompositionShaders, _gbufferResolveShader, _highlightFillShader );
}

void RenderPassManager::startRenderTasks(const RenderParams& params, TaskPool& pool, Task* parentTask)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    Time::ScopedTimer timeAll( *_renderPassTimer );

    RenderStageSchedule submissionSchedule{};
    _stageSchedule.reset();
    for ( U8 stageIndex = 0u; stageIndex < to_base( RenderStage::COUNT ); ++stageIndex )
    {
        const auto& pass = _renderPassData[stageIndex]._pass;
        if ( !DIVIDE_ASSERT( pass != nullptr, "Render stage has no pass" ) )
        {
            return;
        }

        for ( const RenderStage dependency : pass->dependencies() )
        {
            if ( !DIVIDE_ASSERT( submissionSchedule.addDependency( stageIndex, to_base( dependency ) ),
                                 "Invalid render-stage dependency" ) )
            {
                return;
            }
        }

        for ( const RenderStage dependency : pass->recordingDependencies() )
        {
            if ( !DIVIDE_ASSERT( eastl::find( cbegin( pass->dependencies() ), cend( pass->dependencies() ), dependency ) != cend( pass->dependencies() ),
                                 "Render-stage recording dependencies must also be submission dependencies" ) ||
                 !DIVIDE_ASSERT( _stageSchedule.addDependency( stageIndex, to_base( dependency ) ),
                                 "Invalid render-stage recording dependency" ) )
            {
                return;
            }
        }
    }

    if ( !DIVIDE_ASSERT( submissionSchedule.topologicalOrder( _submissionOrder ), "Render-stage dependencies contain a cycle" ) ||
         !DIVIDE_ASSERT( _stageSchedule.isAcyclic(), "Render-stage recording dependencies contain a cycle" ) )
    {
        return;
    }

    _stageSchedule.prepare();
    const bool measureStageRecording = RenderSmokeTest::PerfModeRequested();
    RenderingComponent::CountDisplayLoDs( measureStageRecording );
    for ( U8 i = 0u; i < to_base( RenderStage::COUNT ); ++i )
    {
        _renderPassData[i]._workTask = CreateTask( parentTask,
                                        [&, i, measureStageRecording](const Task& stageTask) {
                                           PROFILE_SCOPE("RenderPass: BuildCommandBuffer", Profiler::Category::Scene );
                                           PROFILE_TAG("Pass IDX", i);

                                           const D64 recordingStartUS = measureStageRecording ? Time::App::ElapsedMicroseconds() : 0.0;
                                           RenderPassData& passData = _renderPassData[i];
                                           {
                                               PROFILE_SCOPE( "RenderPass: Record stage commands", Profiler::Category::Scene );
#if USE_OPTICK
                                               Str<64> stageScopeName{ "Record stage: " };
                                               stageScopeName.append( TypeUtil::RenderStageToString( static_cast<RenderStage>(i) ) );
                                               PROFILE_SCOPE_DYNAMIC( stageScopeName.c_str() );
#endif //USE_OPTICK
                                               Handle<GFX::CommandBuffer> cmdBufferHandle = GFX::AllocateCommandBuffer( TypeUtil::RenderStageToString( static_cast<RenderStage>(i) ), 1024 );
                                               GFX::CommandBuffer* cmdBuffer = GFX::Get(cmdBufferHandle);

                                               passData._memCmd = {};
                                               passData._pass->render(params._playerPass, stageTask, *params._sceneRenderState, *cmdBuffer, passData._memCmd);

                                               Time::ScopedTimer timeGPUFlush( *_processCommandBufferTimer[i] );
                                               cmdBuffer->batch();

                                               I32 drawCount = 0;
                                               for ( const GFX::CommandBase* cmd : cmdBuffer->commands() )
                                               {
                                                   if ( cmd->type() == GFX::CommandType::DRAW_COMMANDS )
                                                   {
                                                       drawCount += to_I32( static_cast<const GFX::DrawCommand*>(cmd)->_drawCommands.size() );
                                                   }
                                               }
                                               _drawCallCount[i] = drawCount;

                                               // Submitted by the main thread in dependency order once every stage has finished recording.
                                               passData._cmdBuffer = cmdBufferHandle;
                                           }
                                           if ( measureStageRecording )
                                           {
                                               _stageRecordingUS[i] += to_U64( Time::App::ElapsedMicroseconds() - recordingStartUS );
                                           }

                                           releaseDependentStages( static_cast<RenderStage>(i) );
                                       });
    }

    _stageSchedule.enqueueRoots( [this, &pool]( const U8 readyStage )
    {
        pool.enqueueJoined( *_renderPassData[readyStage]._workTask, TaskPriority::DONT_CARE_NO_IDLE );
    } );
}

void RenderPassManager::render(const RenderParams& params)
{
    const Memory::ScopedAllocationTag allocTag{ Memory::AllocationPhase::RENDER_RECORDING };
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    _currentView = params._playerPass;

    // The pass timers are shared by every player pass, and a timer has one parent: the first player's render timer.
    if (params._parentTimer != nullptr && params._playerPass == 0u && !params._parentTimer->hasChildTimer(*_renderPassTimer))
    {
        params._parentTimer->addChildTimer(*_renderPassTimer);
        params._parentTimer->addChildTimer(*_postFxRenderTimer);
        params._parentTimer->addChildTimer(*_flushCommandBufferTimer);
    }

    GFXDevice& gfx = _context;
    PlatformContext& context = parent().platformContext();
    ProjectManager* projectManager = parent().projectManager().get();
    const U64 frame = GFXDevice::FrameCount();
    if ( std::exchange( _skinPaletteFrame, frame ) != frame )
    {
        // Local players share the poses, so only the first view of a frame prepares them
        _skinPaletteTable.beginFrame();
        SceneGraph& sceneGraph            = *projectManager->activeProject()->getActiveScene()->sceneGraph();
        AnimationSystem* const animations = sceneGraph.GetECSEngine().GetSystemManager()->GetSystem<AnimationSystem>();
        if ( animations != nullptr )
        {
            animations->requestSkinPalettes( _skinPaletteTable );
        }
        _skinPalettes->prepare( _skinPaletteTable );
        if ( animations != nullptr )
        {
            animations->placeSkinPalettes( _skinPalettes->currentBase(), _skinPalettes->previousBase() );
            _skinnedVertices->prepare( animations->components(), size_t{ context.config().rendering.maxSkinnedVertexPoolMB } * 1024u * 1024u );
        }
    }

    // Commands of an earlier view stay queued until the end of the frame, so its targets must live that long
    if ( params._playerPass == 0u && gfx.updatePlanarTargets( RenderingComponent::GetPlanarTargetDemand() ) )
    {
        RenderingComponent::DropPlanarTextures();
    }
    // The in-game and editor interfaces cover the whole window, so each is drawn once per frame, after the last view
    U8 viewCount = projectManager->activePlayerCount();
    if constexpr ( Config::Build::ENABLE_EDITOR )
    {
        viewCount = SceneViewCamera::ViewCount( viewCount, context.editor().editingCamera() );
    }
    const bool isLastView = params._playerPass + 1u >= viewCount;
    RenderPassExecutor::PrepareGPUBuffers( gfx, projectManager->activePlayerCount() );
    for ( const auto& executor : _executors )
    {
        if ( executor != nullptr )
        {
            executor->prepareCommandBuffers( params._playerPass );
        }
    }

    const Camera* cam = Attorney::ProjectManagerRenderPass::DisplayCamera( projectManager );
    const I64 cameraGUID = cam->getGUID();
    const bool cameraCut = _previousCameraGUID[params._playerPass] != cameraGUID;
    if ( cameraCut )
    {
        _context.invalidatePreviousDepthHistory( params._playerPass );
        _context.getRenderer().postFX().getFilterBatch().onCameraCut( params._playerPass );
    }
    _context.recordCameraTrail( params._playerPass, cam->snapshot()._eye, context.kernel().timingData().appCurrentTimeUS(), cameraGUID );

    const Scene& scene = *projectManager->activeProject()->getActiveScene();
    LightPool& activeLightPool = *scene.lightPool();

    // Motion vectors against another camera's matrices would smear the first frame after a cut
    const CameraSnapshot& prevSnapshot = cameraCut ? cam->snapshot() : _context.getCameraSnapshot( params._playerPass );
    _context.setPreviousViewProjectionMatrix( params._playerPass, prevSnapshot._viewMatrix, prevSnapshot._projectionMatrix);

    if ( params._playerPass == 0u )
    {
        // Nothing this frame recorded the CSM targets yet, so they can be recreated here.
        activeLightPool.updateCSMLayout( projectManager->activePlayerCount(), viewCount );
        ShadowMap::updateWorldAOViews( gfx, projectManager->activePlayerCount() );
    }
    activeLightPool.preRenderAllPasses( cam, scene.lightingFrame() );

    Handle<GFX::CommandBuffer> skyLightRenderBufferHandle = GFX::AllocateCommandBuffer( "Sky Light" );
    Handle<GFX::CommandBuffer> postFXCmdBufferHandle = GFX::AllocateCommandBuffer( "PostFX" );
    Handle<GFX::CommandBuffer> postRenderBufferHandle = GFX::AllocateCommandBuffer( "Post Render" );

    GFX::CommandBuffer* skyLightRenderBuffer = GFX::Get( skyLightRenderBufferHandle );
    GFX::CommandBuffer* postFXCmdBuffer = GFX::Get( postFXCmdBufferHandle );
    GFX::CommandBuffer* postRenderBuffer = GFX::Get( postRenderBufferHandle );

    // This buffer runs before the view's other buffers. All views are recorded before any of them runs, so setting the
    // matrix directly would leave every view with the last player's.
    GFX::EnqueueCommand<GFX::SetPreviousViewProjectionCommand>( *skyLightRenderBuffer )->_viewProjectionMatrix =
        _context.previousFrameData( params._playerPass )._previousViewProjectionMatrix;

    {
        PROFILE_SCOPE("RenderPassManager::build post-render buffers", Profiler::Category::Scene);

        Time::ScopedTimer timeCommandsBuild(*_buildCommandBufferTimer);
        GFX::MemoryBarrierCommand memCmd{};
        // This buffer is submitted before every draw of the frame
        _skinPalettes->record( *skyLightRenderBuffer, memCmd );
        _skinnedVertices->record( *_skinPalettes->buffer(), *skyLightRenderBuffer, memCmd );
        {
            PROFILE_SCOPE("RenderPassManager::update sky light", Profiler::Category::Scene );
            SceneEnvironmentProbePool* const probes = projectManager->getEnvProbes();
            // Before the layers are published: it may retire captures or hide partly filtered ones
            probes->redrawIfContentRevised();
            probes->publishProbeLayers( gfx );
            gfx.updateSceneDescriptorSet(*skyLightRenderBuffer, memCmd );
            Attorney::ProjectManagerRenderPass::decalPool( projectManager ).prepareFrame( *skyLightRenderBuffer, memCmd );
            Sky::PrepareCloudShadows( scene.dayNightData()._skyInstance, scene.dayNightData()._sunLight, scene.sceneRuntimeUS(), *skyLightRenderBuffer );
            SceneEnvironmentProbePool::UpdateSkyLight( gfx, *skyLightRenderBuffer, memCmd );
            probes->prepareDebugData();
        }

        // This player's view in the back buffer. The screen target holds only this view, so drawing into it covers all of it.
        const Rect<I32>& targetViewport = params._targetViewport;
        const vec2<U16> viewResolution = gfx.viewResolution();
        const Rect<I32> screenViewport{ 0, 0, to_I32( viewResolution.width ), to_I32( viewResolution.height ) };

        if ( isLastView )
        {
            const Memory::ScopedAllocationTag guiTag{ Memory::AllocationPhase::SCENE_UI };
            context.gui().preDraw( *postFXCmdBuffer, memCmd );
        }
        {

            PROFILE_SCOPE("PostFX: CommandBuffer build", Profiler::Category::Scene);
            Time::ScopedTimer time(*_postFxRenderTimer);
            const auto& renderState = Attorney::ProjectManagerRenderPass::renderState( projectManager );
            const SceneStatePerPlayer& playerState = Attorney::ProjectManagerRenderPass::playerState( projectManager );

            CameraViewEffects cameraEffects{ ._isUnderwater = playerState.cameraUnderwater() };
            float2 lens{};
            if ( CameraAnimator::GetDepthOfField( *cam, lens, cameraEffects._blur ) )
            {
                cameraEffects._lens = lens;
            }

            _context.getRenderer().postFX().apply( params._playerPass,            //idx
                                                   cam->snapshot(),               //cameraSnapshot
                                                   renderState.toneMapSettings(), //sceneSettings
                                                   cameraEffects,                 //cameraEffects
                                                   playerState.viewEffects(),     //viewEffects
                                                   *postFXCmdBuffer );            //bufferInOut
        }
        {
            PROFILE_SCOPE("In-game GUI overlays", Profiler::Category::Scene);
            const Memory::ScopedAllocationTag guiTag{ Memory::AllocationPhase::SCENE_UI };
            Time::ScopedTimer timeGUIBuffer(*_processGUISceneTimer);

            GFX::BeginRenderPassCommand beginRenderPassCmd{};
            beginRenderPassCmd._target = RenderTargetNames::SCREEN;
            std::ranges::fill(beginRenderPassCmd._descriptor._drawMask, false);
            beginRenderPassCmd._descriptor._drawMask[to_base(GFXDevice::ScreenTargets::ALBEDO)] = true;
            beginRenderPassCmd._name = "DO_IN_SCENE_UI_PASS";
            beginRenderPassCmd._clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)]._enabled = false;
            GFX::EnqueueCommand(*postFXCmdBuffer, beginRenderPassCmd);

            Attorney::ProjectManagerRenderPass::drawCustomUI(projectManager, screenViewport, *postFXCmdBuffer, memCmd);
            if constexpr(Config::Build::ENABLE_EDITOR)
            {
                const Memory::ScopedAllocationTag editorTag{ Memory::AllocationPhase::EDITOR_UI };
                context.editor().drawScreenOverlay(cam, screenViewport, *postFXCmdBuffer, memCmd);
            }

            GFX::EnqueueCommand(*postFXCmdBuffer, GFX::EndRenderPassCommand{});
        }

        Attorney::ProjectManagerRenderPass::postRender( projectManager, *postFXCmdBuffer, memCmd );

        {
            PROFILE_SCOPE("Flush to backbuffer", Profiler::Category::Scene);

            GFX::BeginRenderPassCommand beginRenderPassCmd{};
            beginRenderPassCmd._name = "Flush Display";
            // Each player's pass draws only its own viewport: clearing again would erase the views drawn before it
            beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::BLACK, params._playerPass == 0u };
            beginRenderPassCmd._descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
            beginRenderPassCmd._target = RenderTargetNames::BACK_BUFFER;
            GFX::EnqueueCommand(*postFXCmdBuffer, beginRenderPassCmd);

            const auto& screenAtt = gfx.renderTargetPool().getRenderTarget(RenderTargetNames::SCREEN)->getAttachment(RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO);
            const auto& texData = Get(screenAtt->texture())->getView();
            {
                PROFILE_SCOPE("Backbuffer GUI overlays", Profiler::Category::Scene);
                const Memory::ScopedAllocationTag guiTag{ Memory::AllocationPhase::SCENE_UI };
                Time::ScopedTimer timeGUIBuffer(*_processGUIDisplayTimer);
                gfx.drawTextureInViewport(texData, screenAtt->_descriptor._sampler, targetViewport, false, false, false, *postFXCmdBuffer );
                context.gui().draw(targetViewport, *postFXCmdBuffer, memCmd);
                if ( isLastView )
                {
                    const vec2<U16> resolution = gfx.renderingResolution();
                    context.gui().drawWindowOverlay( gfx, { 0, 0, to_I32( resolution.width ), to_I32( resolution.height ) }, *postFXCmdBuffer );
                }
                gfx.renderDebugUI(targetViewport, *postFXCmdBuffer, memCmd);
            }

            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( *postFXCmdBuffer );
        }

        GFX::EnqueueCommand( *postFXCmdBuffer, memCmd );

        postFXCmdBuffer->batch();
    }

    TaskPool& pool = context.taskPool(TaskPoolType::RENDERER);
    Task* renderTask = CreateTask( TASK_NOP );
    startRenderTasks(params, pool, renderTask);
    pool.enqueueJoined( *renderTask );
    
    GFX::MemoryBarrierCommand flushMemCmd{};
    {
        PROFILE_SCOPE("RenderPassManager::FlushCommandBuffers", Profiler::Category::Scene );
        const Memory::ScopedAllocationTag submitTag{ Memory::AllocationPhase::RENDER_SUBMISSION };
        Time::ScopedTimer timeCommands(*_flushCommandBufferTimer);

        gfx.flushCommandBuffer(MOV(skyLightRenderBufferHandle));

        pool.wait( *renderTask );
        for ( const U8 stageIndex : _submissionOrder )
        {
            RenderPassData& passData = _renderPassData[stageIndex];
            if ( passData._cmdBuffer != INVALID_HANDLE<GFX::CommandBuffer> )
            {
                gfx.flushCommandBuffer( MOV( passData._cmdBuffer ) );
                passData._cmdBuffer = INVALID_HANDLE<GFX::CommandBuffer>;
            }
        }
        activeLightPool.patchShadowIndices( flushMemCmd );
        RenderPassExecutor::FlushBuffersToGPU(flushMemCmd);

        if ( RenderSmokeTest::PerfModeRequested() ) [[unlikely]]
        {
            // Per-pass GPU timings and GL pipeline statistics only run while stats are requested; frame GPU time is always measured.
            _context.queryPerformanceStats( true );
            _context.queryGPUScopeTimings( RenderSmokeTest::GPUScopeTimingsRequested() );
            ++_stageRecordingFrames;
            if ( GFXDevice::FrameCount() % PERF_METRICS_LOG_INTERVAL == 0u )
            {
                logPerfMetrics();
            }
        }

        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            // The editor UI's vertex buffers have one slot per frame: drawing it once per view would overwrite slots the GPU
            // is still reading.
            if ( isLastView && !Attorney::KernelGFXDevice::splashPresenting( context.kernel() ) )
            {
                const Memory::ScopedAllocationTag editorTag{ Memory::AllocationPhase::EDITOR_UI };
                Attorney::EditorRenderPassExecutor::getCommandBuffer(context.editor(), *postRenderBuffer, flushMemCmd);
            }
        }

        for ( RenderPassData& passData : _renderPassData )
        {
            if ( !GFX::Merge( &flushMemCmd, &passData._memCmd ) )
            {
                NOP();
            }
        }
    }
    {
        PROFILE_SCOPE( "PostFX: CommandBuffer flush", Profiler::Category::Scene );
        const Memory::ScopedAllocationTag submitTag{ Memory::AllocationPhase::RENDER_SUBMISSION };
        _context.flushCommandBuffer( MOV(postFXCmdBufferHandle) );
    }
    {
        Time::ScopedTimer time(*_blitToDisplayTimer);
        const Memory::ScopedAllocationTag submitTag{ Memory::AllocationPhase::RENDER_SUBMISSION };
        GFX::EnqueueCommand( *postRenderBuffer, flushMemCmd );
        gfx.flushCommandBuffer( MOV(postRenderBufferHandle) );
    }

    _context.setCameraSnapshot(params._playerPass, cam->snapshot());
    _previousCameraGUID[params._playerPass] = cameraGUID;
}

RenderPass& RenderPassManager::setRenderPass(const RenderStage renderStage, const vector<RenderStage>& dependencies, const vector<RenderStage>& recordingDependencies)
{
    DIVIDE_ASSERT(Runtime::isMainThread());

    RenderPass* item = nullptr;

    if (_executors[to_base(renderStage)] == nullptr)
    {
        _executors[to_base(renderStage)] = std::make_unique<RenderPassExecutor>(*this, _context, renderStage);
        _renderPassData[to_base(renderStage)]._pass = std::make_unique<RenderPass>( *this, _context, renderStage, dependencies );
        if ( renderStage == RenderStage::SHADOW || renderStage == RenderStage::REFLECTION || renderStage == RenderStage::REFRACTION )
        {
            ViewBatch& batch = _viewBatches[to_base( renderStage )];
            batch._viewCapacity = TotalPassCountForStage( renderStage );
            if (renderStage == RenderStage::SHADOW)
            {
                batch._viewCapacity += Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS *
                                       Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT +
                                       Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS;
            }
            batch._views = std::make_unique<ViewRecording[]>( batch._viewCapacity );
            batch._schedule.reserve( batch._viewCapacity );
            for ( size_t lane = 0u; lane < batch._lanes.size(); ++lane )
            {
                batch._lanes[lane] = std::make_unique<RenderPassExecutor>( *this, _context, renderStage, to_U8( lane ), to_U8( RenderViewSchedule::LANE_COUNT ) );
            }
        }
    }

    item = _renderPassData[to_base( renderStage )]._pass.get();
    item->dependencies( dependencies );
    item->recordingDependencies( recordingDependencies );
    return *item;
}

U32 RenderPassManager::getLastTotalBinSize(const RenderStage renderStage) const noexcept
{
    return getPassForStage(renderStage).getLastTotalBinSize();
}

void RenderPassManager::logPerfMetrics()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );
    const PerformanceMetrics& metrics = _context.getPerformanceMetrics();

    string stageCounts;
    string stageRecording;
    const U32 recordedFrames = std::max( _stageRecordingFrames, 1u );
    D64 totalRecordingMS = 0.0;
    for ( U8 i = 0u; i < to_base( RenderStage::COUNT ); ++i )
    {
        const RenderStage stage = static_cast<RenderStage>(i);
        stageCounts.append( Util::StringFormat( "{}={}/{} ", TypeUtil::RenderStageToString( stage ), _drawCallCount[i],
                                                _renderPassData[i]._pass != nullptr ? getLastTotalBinSize( stage ) : 0u ) );
        const D64 recordingMS = Time::MicrosecondsToMilliseconds<D64>( _stageRecordingUS[i] ) / to_D64( recordedFrames );
        totalRecordingMS += recordingMS;
        stageRecording.append( Util::StringFormat( "{}={:.2f} ", TypeUtil::RenderStageToString( stage ), recordingMS ) );
        _stageRecordingUS[i] = 0u;
    }
    _stageRecordingFrames = 0u;

    const RenderingComponent::DisplayLoDCounts lodCounts = RenderingComponent::ConsumeDisplayLoDCounts();
    const auto appendLoDCounts = [recordedFrames]( string& target, const RenderingComponent::DisplayLoDCounts::LevelCounts& counts )
    {
        for ( U8 i = 0u; i < RenderingComponent::MAX_LOD_LEVEL; ++i )
        {
            target.append( Util::StringFormat( "L{}={:.1f} ", i, to_D64( counts[i] ) / to_D64( recordedFrames ) ) );
        }
    };
    string displayLoDs;
    appendLoDCounts( displayLoDs, lodCounts._nodes );
    for ( U8 group = 0u; group < RenderingComponent::LoDCounterGroupCount(); ++group )
    {
        displayLoDs.append( Util::StringFormat( "{}: ", RenderingComponent::LoDCounterGroupName( group ) ) );
        appendLoDCounts( displayLoDs, lodCounts._groups[group] );
    }
    // Fixed sizes only: render packages allocate per stage pass on first use, and their command buffers come from a pool.
    constexpr size_t renderedNodeBytes = sizeof( SceneGraphNode ) + sizeof( RenderingComponent ) + sizeof( TransformComponent ) + sizeof( BoundsComponent );

    const uint4& cullCount = _context.lastCullCount();
    Console::printfn( "[PerfMetrics] frame={} gpuMS={:.2f} backendDraws={} hiZCulled={} hiZOverflow={} hiZSkipped={} stageDraws/binItems: {}",
                      GFXDevice::FrameCount(), metrics._gpuTimeInMS, _context.frameDrawCallsPrev(), cullCount.x, cullCount.y, cullCount.w, stageCounts );
    // Per-frame means since the previous log. Stages record in parallel, so the sum is CPU work, not frame latency.
    Console::printfn( "[PerfMetrics] cpuStageMS frames={} sumMS={:.2f} stages: {}", recordedFrames, totalRecordingMS, stageRecording );
    // Per-frame means of the display stage's nodes per drawn LoD level: every node, then each registered counter group.
    Console::printfn( "[PerfMetrics] lodLevels frames={} display: {}renderPackages={} packageBytes={} nodeBytes={}", recordedFrames, displayLoDs,
                      RenderingComponent::RenderPackageCount(), RenderingComponent::RenderPackageBytes(), renderedNodeBytes );

    // Median / 99th percentile over the last frames. Each phase is summarised on its own, so the medians don't add up exactly.
    const Time::MainThreadTimings::Report mainThread = _context.context().kernel().mainThreadTimings().report();
    string mainThreadPhases;
    for ( size_t i = 0u; i < mainThread._phases.size(); ++i )
    {
        const Time::MainThreadTimings::Summary& phase = mainThread._phases[i];
        mainThreadPhases.append( Util::StringFormat( " {}={:.2f}/{:.2f}", Time::Names::mainThreadPhase[i], phase._medianMS, phase._p99MS ) );
    }
    Console::printfn( "[PerfMetrics] mainThreadMS median/p99 frames={} frame={:.2f}/{:.2f}{} inputAge={:.2f}/{:.2f} inputAgeFrames={} framesInFlight={}",
                      mainThread._frameCount, mainThread._frame._medianMS, mainThread._frame._p99MS, mainThreadPhases,
                      mainThread._inputAge._medianMS, mainThread._inputAge._p99MS, mainThread._inputAgeCount, _context.framesInFlight() );

    FrameSlotIdleStats& slotIdles = _context.frameSlotIdleStats();
    const U64 pacingFrame = GFXDevice::FrameCount();
    Console::printfn( "[FramePacing] frames={} slotBusyIdles={} idleSumMS={:.2f} idleMaxMS={:.2f}", slotIdles.windowFrames( pacingFrame ),
                      slotIdles._idleCount, Time::MicrosecondsToMilliseconds<D64>( slotIdles._totalUS ),
                      Time::MicrosecondsToMilliseconds<D64>( slotIdles._maxUS ) );
    slotIdles.resetAtFrame( pacingFrame );

    GPUPassTimingTable& passTimings = _context.gpuPassTimings();
    const auto& bindings = _context.resourceBindingMetrics().previous();
    Console::printfn( "[BindingMetrics] commands={} material={} overlaySlots={} uniformCommits/changed={}/{} fallbackChecks/sets={}/{} resolveImages/buffers={}/{}",
                      bindings._commands, bindings._materialCommands, bindings._overrideSlots, bindings._uniformCommits, bindings._uniformChanges,
                      bindings._fallbackChecks, bindings._fallbackSets, bindings._imageResolutions, bindings._bufferResolutions );
    Console::printfn( "[BindingMetrics] compiledHits/misses={} / {} compiledCacheBytes={} pushes/writes={}/{} samplers0to9/10to11/bufferWrites={}/{}/{} glTexture/bufferVisits={}/{} drawSets={} uniqueEffective={} overflow={} uniqueMaterialLayouts={} overflow={} diagnosticBytes={} growths={}",
                      bindings._compiledBindingHits, bindings._compiledBindingMisses, bindings._compiledBindingCacheBytes,
                      bindings._pushCalls, bindings._pushWrites, bindings._materialWrites, bindings._viewWrites, bindings._bufferWrites,
                      bindings._glTextureVisits, bindings._glBufferVisits, bindings._drawSets, bindings._uniqueEffectiveSets, bindings._effectiveOverflow,
                      bindings._uniqueMaterialLayouts, bindings._materialOverflow, _context.resourceBindingMetrics().storageBytes(), bindings._storageGrowths );
    const auto bindingStorage = GetResourceBindingStorageStats();
    Console::printfn( "[BindingMetrics] recordsPublished={} liveRecords={} liveRecordBytes={}",
                      bindingStorage._published, bindingStorage._live, bindingStorage._live * sizeof( ResourceBindingSet ) );

    const DrawBatchingCounters& batching = _context.drawBatchingMetrics().previous();
    string recordsPerCall, candidates, runStops, runNext;
    for ( const U64 calls : batching._recordsPerCall )
    {
        recordsPerCall.append( Util::StringFormat( "{}/", calls ) );
    }
    recordsPerCall.pop_back();
    for ( size_t i = 0u; i < batching._candidates.size(); ++i )
    {
        candidates.append( Util::StringFormat( "{}={} ", GFX::Names::indirectDrawCandidate[i], batching._candidates[i] ) );
    }
    for ( size_t i = 0u; i < batching._runStops.size(); ++i )
    {
        runStops.append( Util::StringFormat( "{}={} ", GFX::Names::indirectBatchStop[i], batching._runStops[i] ) );
    }
    for ( size_t i = 0u; i < batching._runNext.size(); ++i )
    {
        if ( batching._runNext[i] > 0u )
        {
            const char* name = i == to_size( GFX::CommandType::COUNT ) ? "END_OF_BUFFER" : GFX::Names::commandType[i];
            runNext.append( Util::StringFormat( "{}={} ", name, batching._runNext[i] ) );
        }
    }
    Console::printfn( "[DrawBatching] drawCmds={} genericDraws={} nativeCalls={} indirectCalls={} indirectRecords={} collectedRuns/records={}/{} recordsPerCall[1,2-3,4-7,8-15,16-31,32-63,64-127,128+]={}",
                      batching._drawCommands, batching._genericDraws, batching._nativeCalls, batching._indirectCalls, batching._indirectRecords,
                      batching._collectedRuns, batching._collectedRecords, recordsPerCall );
    Console::printfn( "[DrawBatching] candidates: {}", candidates );
    Console::printfn( "[DrawBatching] runs={} stops: {}next: {}", batching._runs, runStops, runNext );
    if ( passTimings._frameCount > 0u )
    {
        std::array<size_t, GPU_PASS_TIMESTAMP_CAPACITY> order{};
        for ( size_t i = 0u; i < passTimings._entryCount; ++i )
        {
            order[i] = i;
        }
        const auto orderEnd = order.begin() + passTimings._entryCount;
        std::sort( order.begin(), orderEnd, [&passTimings]( const size_t lhs, const size_t rhs )
        {
            return passTimings._entries[lhs]._totalMS > passTimings._entries[rhs]._totalMS;
        });

        D64 totalMS = 0.0;
        string passList;
        for ( size_t i = 0u; i < passTimings._entryCount; ++i )
        {
            const GPUPassTimingTable::Entry& entry = passTimings._entries[order[i]];
            const D64 avgMS = entry._totalMS / passTimings._frameCount;
            totalMS += avgMS;
            if ( i < PERF_METRICS_TOP_GPU_PASSES )
            {
                passList.append( Util::StringFormat( "[{}]={:.2f} ", entry._name.c_str(), avgMS ) );
            }
        }
        Console::printfn( "[PerfMetrics] gpuPasses frames={} sumMS={:.2f} top: {}", passTimings._frameCount, totalMS, passList );
    }
    passTimings.reset();
}

const RenderPass& RenderPassManager::getPassForStage(const RenderStage renderStage) const noexcept
{
    return *_renderPassData[to_base(renderStage)]._pass;
}

void RenderPassManager::doCustomPass(Camera* const camera, RenderPassParams params, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut)
{
    ProjectManager* projectManager = _parent.projectManager().get();
    const PlayerIndex playerPass = projectManager->playerPass();
    // Compare the cameras, not their poses: the editor can copy a player's pose into its own camera
    const Camera* ownCamera = projectManager->activeProject()->getActiveScene()->playerCamera( playerPass, true );
    params._eyePlayer = camera == ownCamera ? playerPass : ViewAttachment::NO_PLAYER;

    const RenderStage stage = params._stagePass._stage;
    ViewBatch& batch = _viewBatches[to_base( stage )];
    if ( batch._destination != nullptr )
    {
        if ( batch._destination != &bufferInOut )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "A deferred view must record into its batch destination" );
        }
        (void)camera->updateLookAt();
        if ( batch._usedViews >= batch._viewCapacity )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Render view batch exceeds its configured stage capacity" );
        }
        ViewRecording& view = batch._views[batch._usedViews++];
        view._camera = camera->snapshot();
        view._frustum.set( camera->getFrustum() );
        view._params = params;
        view._position = bufferInOut.commands().size();
        view._commands.clear();
        view._memory._bufferLocks.clear();
        view._memory._textureLayoutChanges.clear();
        view._pendingShader = false;
        view._pendingShaderOut = params._pendingShaderOut;
        if ( params._pendingShaderOut != nullptr )
        {
            view._params._pendingShaderOut = &view._pendingShader;
        }
        view._dynamicNodes = false;
        view._dynamicNodesOut = params._dynamicNodesOut;
        if ( params._dynamicNodesOut != nullptr )
        {
            view._params._dynamicNodesOut = &view._dynamicNodes;
        }
        view._lightData = params._refreshLightData
            ? Attorney::ProjectManagerRenderPass::prepareLightData( _parent.projectManager().get(), params._stagePass, view._camera, memCmdInOut )
            : LightDataBinding{};
        batch._schedule.add( IndexForStage( params._stagePass ) );
        return;
    }

    RenderPassExecutor& executor = *_executors[to_base( stage )];
    executor.doCustomPass(_currentView, camera, params, bufferInOut, memCmdInOut);
    const auto source = executor.passData();
    const auto destination = getPassForStage( stage ).getPassData();
    *destination._lastCommandCount = *source._lastCommandCount;
    *destination._lastNodeCount = *source._lastNodeCount;
}

void RenderPassManager::beginViewBatch( const RenderStage stage, const PlayerIndex player, GFX::CommandBuffer& destination )
{
    ViewBatch& batch = _viewBatches[to_base( stage )];
    if ( batch._destination != nullptr || stage == RenderStage::DISPLAY || stage == RenderStage::NODE_PREVIEW )
    {
        DIVIDE_UNEXPECTED_CALL_MSG( "Invalid or nested render view batch" );
    }
    batch._destination = &destination;
    batch._player = player;
    batch._usedViews = 0u;
    batch._schedule.reset();
}

void RenderPassManager::releaseDependentStages( const RenderStage stage )
{
    TaskPool& pool = _parent.platformContext().taskPool( TaskPoolType::RENDERER );
    _stageSchedule.complete( to_base( stage ), [this, &pool]( const U8 readyStage )
    {
        pool.enqueueJoined( *_renderPassData[readyStage]._workTask, TaskPriority::DONT_CARE_NO_IDLE );
    } );
}

void RenderPassManager::finishViewBatch( const RenderStage stage, GFX::MemoryBarrierCommand& memCmdInOut )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );
    ViewBatch& batch = _viewBatches[to_base( stage )];
    if ( batch._destination == nullptr )
    {
        DIVIDE_UNEXPECTED_CALL_MSG( "Render view batch was not started" );
    }
    for ( size_t lane = 0u; lane < batch._lanes.size(); ++lane )
    {
        if ( batch._schedule.usesLane( lane ) )
        {
            batch._lanes[lane]->prepareCommandBuffers( batch._player );
        }
    }
    batch._schedule.record( _parent.platformContext().taskPool( TaskPoolType::RENDERER ), [&]( const size_t lane, const size_t index )
    {
        ViewRecording& view = batch._views[index];
        RenderPassExecutor& executor = *batch._lanes[lane];
        executor.doCustomPass( batch._player, view._camera, view._frustum, view._params,
                               view._lightData, view._commands, view._memory );
        const auto counts = executor.passData();
        view._commandCount = *counts._lastCommandCount;
        view._nodeCount = *counts._lastNodeCount;
    }, !RenderSmokeTest::SerialViewRecordingRequested() );
    // Reverse insertion preserves original offsets, including consecutive empty slots.
    for ( size_t i = batch._usedViews; i > 0u; --i )
    {
        ViewRecording& view = batch._views[i - 1u];
        batch._destination->insert( MOV( view._commands ), view._position );
    }
    for ( size_t i = 0u; i < batch._usedViews; ++i )
    {
        ViewRecording& view = batch._views[i];
        (void)GFX::Merge( &memCmdInOut, &view._memory );
        if ( view._pendingShaderOut != nullptr )
        {
            *view._pendingShaderOut |= view._pendingShader;
        }
        if ( view._dynamicNodesOut != nullptr )
        {
            *view._dynamicNodesOut |= view._dynamicNodes;
        }
    }
    if ( batch._usedViews > 0u )
    {
        const ViewRecording& last = batch._views[batch._usedViews - 1u];
        const auto counts = getPassForStage( stage ).getPassData();
        *counts._lastCommandCount = last._commandCount;
        *counts._lastNodeCount = last._nodeCount;
    }
    batch._destination = nullptr;
}

}
