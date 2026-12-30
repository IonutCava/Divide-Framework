// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/RenderPass.h"
#include "Rendering/RenderPass/Headers/PassFeatures.h"
#include "Headers/NodeBufferedData.h"

#include "Core/Headers/Kernel.h"
#include "Editor/Headers/Editor.h"
#include "Core/Headers/Configuration.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Managers/Headers/ProjectManager.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"

#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Geometry/Material/Headers/Material.h"

#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"

namespace Divide
{

    namespace
    {
        template<U8 Budget>
        struct RefBudget
        {
            U8 g_crtBudget = 0u;

            bool isInBudget()   noexcept { return g_crtBudget < Budget; }
            void resetBudget()  noexcept { g_crtBudget = 0u; }
            void updateBudget() noexcept { ++g_crtBudget; }
            U8   currentEntry() noexcept { return g_crtBudget; }
        };

        template<ReflectorType RT>
        struct ReflectionUtil : std::conditional_t<RT == ReflectorType::PLANAR, RefBudget<Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW>, RefBudget<Config::MAX_REFLECTIVE_CUBE_NODES_IN_VIEW>>
        {
            static_assert(RT != ReflectorType::COUNT);
        };

        template<RefractorType RT>
        struct RefractionUtil : std::conditional_t<RT == RefractorType::PLANAR, RefBudget<Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW>, RefBudget<Config::MAX_REFRACTIVE_CUBE_NODES_IN_VIEW>>
        {
            static_assert(RT != RefractorType::COUNT);
        };

        static ReflectionUtil<ReflectorType::PLANAR> g_planarReflectBudget{};
        static ReflectionUtil<ReflectorType::CUBE>   g_cubeReflectBudget{};
        static RefractionUtil<RefractorType::PLANAR> g_planarRefractBudget{};
        static RefractionUtil<RefractorType::CUBE>   g_cubeRefractBudget{};
    }

    RenderPass::RenderPass( RenderPassManager& parent, GFXDevice& context, const RenderStage renderStage, const vector<RenderStage>& dependencies )
        : _dependencies( dependencies )
        , _context( context )
        , _parent( parent )
        , _config( context.context().config() )
        , _name( TypeUtil::RenderStageToString( renderStage ) )
        , _stageFlag( renderStage )
    {
    }

    RenderPass::PassData RenderPass::getPassData() const noexcept
    {
        return
        {
            ._lastCommandCount = &_lastCmdCount,
            ._lastNodeCount = &_lastNodeCount,
            ._uniforms = &_uniforms
        };
    }

    void RenderPass::render( [[maybe_unused]] const PlayerIndex idx, [[maybe_unused]] const Task& parentTask, const SceneRenderState& renderState, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        _lastNodeCount = 0u;
        switch ( _stageFlag )
        {
            case RenderStage::DISPLAY:
            {
                PROFILE_SCOPE( "RenderPass - Main", Profiler::Category::Scene );

                RenderPassParams params{};
                params._singleNodeRenderGUID = -1;
                params._passName = "MainRenderPass";
                params._stagePass = RenderStagePass{ _stageFlag, RenderPassType::COUNT };

                params._targetDescriptorPrePass._drawMask[to_base( GFXDevice::ScreenTargets::VELOCITY )] = true;
                params._targetDescriptorPrePass._drawMask[to_base( GFXDevice::ScreenTargets::NORMALS )] = true;
                params._targetDescriptorPrePass._keepMSAADataAfterResolve = true;

                params._targetDescriptorMainPass._drawMask[to_base( GFXDevice::ScreenTargets::ALBEDO )] = true;
                params._targetDescriptorMainPass._autoResolveMSAA = false; ///< We use a custom GBuffer resolve for this
                params._targetDescriptorMainPass._keepMSAADataAfterResolve = true;

                params._targetHIZ = RenderTargetNames::UTILS.HI_Z;
                params._clearDescriptorMainPass[RT_DEPTH_ATTACHMENT_IDX]._enabled = false;
                // Behind the splash the backend may skip draws into this target, and a multisampled colour attachment
                // starts undefined. Clear it so skipped pixels never reach SSR, which feeds the lit colour back.
                if ( Warmup::GetRevealGate().armed() )
                {
                    params._clearDescriptorMainPass[to_base( GFXDevice::ScreenTargets::ALBEDO )] = { DefaultColours::BLACK, true };
                }

                //Not everything gets drawn during the depth PrePass (E.g. sky)
                params._clearDescriptorPrePass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
                params._clearDescriptorPrePass[to_base( GFXDevice::ScreenTargets::VELOCITY )] = { VECTOR4_ZERO, true };
                params._clearDescriptorPrePass[to_base( GFXDevice::ScreenTargets::NORMALS )] = { VECTOR4_ZERO, true };
                params._targetOIT = RenderTargetNames::OIT;
                params._target = RenderTargetNames::SCREEN;
                params._useMSAA = _config.rendering.MSAASamples > 0u;

                GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Main Display Pass";

                const auto& manager   = _parent.parent().projectManager();
                Camera* displayCamera = Attorney::ProjectManagerCameraAccessor::DisplayCamera( manager.get() );
                _parent.doCustomPass( displayCamera, params, bufferInOut, memCmdInOut );
                const CameraSnapshot& camSnapshot = displayCamera->snapshot();

                GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = camSnapshot;

                GFX::BeginRenderPassCommand* beginRenderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
                beginRenderPassCmd->_name = "DO_POST_RENDER_PASS";
                beginRenderPassCmd->_target = RenderTargetNames::SCREEN; ///< Resolve here since rendering should be done
                beginRenderPassCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::ALBEDO )] = true;

                GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Debug Draw Pass";
                Attorney::ProjectManagerRenderPass::debugDraw( _parent.parent().projectManager().get(), bufferInOut, memCmdInOut );
                GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

                if constexpr ( Config::Build::ENABLE_EDITOR )
                {
                    Attorney::EditorRenderPassExecutor::postRender( _context.context().editor(), RenderStage::DISPLAY, camSnapshot, RenderTargetNames::SCREEN, bufferInOut, memCmdInOut );
                }

                GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );

                GFX::EnqueueCommand<GFX::PopCameraCommand>( bufferInOut );

                GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
            } break;
            case RenderStage::NODE_PREVIEW:
            {
                if constexpr( Config::Build::ENABLE_EDITOR )
                {
                    PROFILE_SCOPE( "RenderPass - Node Preview", Profiler::Category::Scene );
                    const Editor& editor = _context.context().editor();
                    const PreviewView& view = editor.previewView();
                    if ( editor.running() && view._camera != nullptr )
                    {
                        RenderPassParams params = {};
                        SetDefaultDrawDescriptor(params);

                        params._singleNodeRenderGUID = renderState.singleNodeRenderGUID();
                        params._singleNodeRoot       = view._detachedRoot;
                        params._singleNodeIncludeSky = false;
                        params._refreshLightData     = FeaturesForStage( _stageFlag )._sceneLighting;
                        params._minExtents.set( 1.0f );
                        params._stagePass = { _stageFlag, RenderPassType::COUNT };
                        params._target = view._target;
                        params._pendingShaderOut = view._pendingShaderOut;
                        params._passName = "Node Preview";
                        params._clearDescriptorPrePass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
                        RTClearEntry& background = params._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )];
                        background = { view._background, true };
                        params._targetDescriptorPrePass._keepMSAADataAfterResolve = true;
                        params._targetDescriptorMainPass._autoResolveMSAA = false; ///< We use a custom GBuffer resolve for this
                        params._targetDescriptorMainPass._keepMSAADataAfterResolve = true;

                        if ( view._checker != nullptr )
                        {
                            GFX::BeginRenderPassCommand* checkerPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
                            checkerPassCmd->_name = "NODE_PREVIEW_CHECKER";
                            checkerPassCmd->_target = params._target;
                            checkerPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
                            checkerPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = std::exchange( background, {} );
                            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = view._checker;
                            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData.data[0]._vec[0].x = view._checkerCell;
                            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
                            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
                        }

                        _parent.doCustomPass( view._camera, params, bufferInOut, memCmdInOut );

                        const CameraSnapshot& camSnapshot = view._camera->snapshot();
                        GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = camSnapshot;

                        GFX::BeginRenderPassCommand* beginRenderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
                        beginRenderPassCmd->_name = "DO_POST_RENDER_PASS";
                        beginRenderPassCmd->_target = params._target; ///< Resolve here since rendering should be done
                        beginRenderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

                        Attorney::EditorRenderPassExecutor::postRender( _context.context().editor(), RenderStage::NODE_PREVIEW, camSnapshot, params._target, bufferInOut, memCmdInOut );

                        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );

                        GFX::EnqueueCommand<GFX::PopCameraCommand>( bufferInOut );
                    }
                }
            } break;
            case RenderStage::SHADOW:
            {
                PROFILE_SCOPE( "RenderPass - Shadow", Profiler::Category::Scene );
                if ( _config.rendering.shadowMapping.enabled )
                {
                    ProjectManager* mgr = _parent.parent().projectManager().get();
                    LightPool& lightPool = Attorney::ProjectManagerRenderPass::lightPool( mgr );

                    const Camera* camera = Attorney::ProjectManagerCameraAccessor::DisplayCamera( mgr );

                    GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Shadow Render Stage";
                    lightPool.sortLightData( RenderStage::SHADOW, camera->snapshot() );
                    lightPool.generateShadowMaps( idx, *camera, bufferInOut, memCmdInOut );

                    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
                }
            } break;

            case RenderStage::REFLECTION:
            {
                ProjectManager* mgr    = _parent.parent().projectManager().get();
                Camera*         camera = Attorney::ProjectManagerCameraAccessor::DisplayCamera( mgr );

                _parent.beginViewBatch( _stageFlag, idx, bufferInOut );
                GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Reflection Pass";
                {
                    PROFILE_SCOPE( "RenderPass - Probes", Profiler::Category::Scene );
                    SceneEnvironmentProbePool::Prepare();

                    SceneEnvironmentProbePool* envProbPool = Attorney::SceneRenderPass::getEnvProbes( mgr->activeProject()->getActiveScene() );
                    envProbPool->lockProbeList();
                    const EnvironmentProbeList& probes = envProbPool->sortAndGetLocked( camera->snapshot()._eye );
                    U32 probeIdx = 0u;
                    for ( const auto& probe : probes )
                    {
                        if ( probe->refresh( bufferInOut, memCmdInOut ) && ++probeIdx == Config::MAX_REFLECTIVE_PROBES_PER_PASS )
                        {
                            break;
                        }
                    }
                    envProbPool->unlockProbeList();
                }
                {
                    PROFILE_SCOPE( "RenderPass - Reflection", Profiler::Category::Scene );
                    static VisibleNodeList<> s_Nodes;
                    //Update classic reflectors (e.g. mirrors, water, etc)
                    mgr->getSortedReflectiveNodes( camera, true, s_Nodes );

                    // While in budget, update reflections
                    g_planarReflectBudget.resetBudget();
                    g_cubeReflectBudget.resetBudget();

                    for ( size_t i = 0u; i < s_Nodes.size(); ++i )
                    {
                        const VisibleNode& node = s_Nodes.node( i );
                        RenderingComponent* const rComp = node._node->get<RenderingComponent>();

                        if ( Attorney::RenderingCompRenderPass::updateReflection( *rComp,
                                                                                  ReflectorType::PLANAR,
                                                                                  g_planarReflectBudget.currentEntry(),
                                                                                  g_planarReflectBudget.isInBudget(),
                                                                                  camera,
                                                                                  bufferInOut,
                                                                                  memCmdInOut ) )
                        {
                            g_planarReflectBudget.updateBudget();
                            continue;
                        }
                        if ( Attorney::RenderingCompRenderPass::updateReflection( *rComp,
                                                                                  ReflectorType::CUBE,
                                                                                  g_cubeReflectBudget.currentEntry(),
                                                                                  g_cubeReflectBudget.isInBudget(),
                                                                                  camera,
                                                                                  bufferInOut,
                                                                                  memCmdInOut ) )
                        {
                            g_cubeReflectBudget.updateBudget();
                        }
                    }
                }
                // The views are only queued so far, but every reflector has its texture, which is all the later stages wait for.
                _parent.releaseDependentStages( _stageFlag );
                _parent.finishViewBatch( _stageFlag, memCmdInOut );
                GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

            } break;

            case RenderStage::REFRACTION:
            {
                static VisibleNodeList<> s_Nodes;

                _parent.beginViewBatch( _stageFlag, idx, bufferInOut );
                GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Refraction Pass";

                PROFILE_SCOPE( "RenderPass - Refraction", Profiler::Category::Scene );
                const ProjectManager* mgr    = _parent.parent().projectManager().get();
                Camera*               camera = Attorney::ProjectManagerCameraAccessor::DisplayCamera( mgr );
                {
                    mgr->getSortedRefractiveNodes( camera, true, s_Nodes );
                    // While in budget, update refractions
                    g_planarRefractBudget.resetBudget();
                    g_cubeRefractBudget.resetBudget();

                    for ( size_t i = 0; i < s_Nodes.size(); ++i )
                    {
                        const VisibleNode& node = s_Nodes.node( i );
                        RenderingComponent* const rComp = node._node->get<RenderingComponent>();
                        if ( Attorney::RenderingCompRenderPass::updateRefraction( *rComp,
                                                                                  RefractorType::PLANAR,
                                                                                  g_planarRefractBudget.currentEntry(),
                                                                                  g_planarRefractBudget.isInBudget(),
                                                                                  camera,
                                                                                  bufferInOut,
                                                                                  memCmdInOut ) )
                        {
                            g_planarRefractBudget.updateBudget();
                            continue;
                        }
                        if ( Attorney::RenderingCompRenderPass::updateRefraction( *rComp,
                                                                                  RefractorType::CUBE,
                                                                                  g_cubeRefractBudget.currentEntry(),
                                                                                  g_cubeRefractBudget.isInBudget(),
                                                                                  camera,
                                                                                  bufferInOut,
                                                                                  memCmdInOut ) )
                        {
                            g_cubeRefractBudget.updateBudget();
                        }
                    }
                }

                // As for reflections: every refractor has its texture now.
                _parent.releaseDependentStages( _stageFlag );
                _parent.finishViewBatch( _stageFlag, memCmdInOut );
                GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

            } break;

            case RenderStage::COUNT:
            default:
                DIVIDE_UNEXPECTED_CALL();
        };
    }

} //namespace Divide
