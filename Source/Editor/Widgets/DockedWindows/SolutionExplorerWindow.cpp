// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/SolutionExplorerWindow.h"
#include "Editor/Headers/Utils.h"

#include "Editor/Headers/Editor.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Geometry/Shapes/Headers/Object3D.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Managers/Headers/ProjectManager.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Physics/Headers/PXDevice.h"

#include "Graphs/Headers/SceneGraph.h"

#include "Dynamics/Entities/Particles/Headers/ParticleEmitter.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "ECS/Components/Headers/ScriptComponent.h"
#include "ECS/Components/Headers/UnitComponent.h"

#include <IconsForkAwesome.h>
#include <imgui_internal.h>

namespace Divide {
    namespace {
        bool s_onlyVisibleNodes = false;
        SceneNodeType g_currentNodeType = SceneNodeType::TYPE_TRANSFORM;
        SceneGraphNodeDescriptor g_nodeDescriptor;
        ParticleEmitterSettings g_particleSettings{};
    }

    SolutionExplorerWindow::SolutionExplorerWindow(Editor& parent, PlatformContext& context, const Descriptor& descriptor, const Content content)
        : DockedWindow(parent, descriptor),
          PlatformContextComponent(context),
          _content(content)
    {
    }

    SolutionExplorerWindow::~SolutionExplorerWindow()
    {
        releasePerformanceQueries();
    }

    void SolutionExplorerWindow::backgroundUpdateInternal()
    {
        _frameRateLimitState.observe(context().config().runtime.frameRateLimit);
        // Background updates precede drawing, so visibility here is from the completed editor frame.
        if (!_parent.running() || !visible() || !enabled())
        {
            releasePerformanceQueries();
        }
    }

    void SolutionExplorerWindow::releasePerformanceQueries()
    {
        // Never release a query that was already requested when this panel opened.
        if (std::exchange(_panelEnabledPipelineStats, false))
        {
            context().gfx().queryPipelineStatistics(false);
        }
        if (std::exchange(_panelEnabledPerformanceStats, false))
        {
            context().gfx().queryPerformanceStats(false);
        }
        _maxLocksInFlight = 0u;
    }

    void SolutionExplorerWindow::sampleFrameTime()
    {
        _frameTimeAccum -= _frameTimes[_frameTimeIndex];
        _frameTimes[_frameTimeIndex] = ImGui::GetIO().DeltaTime * 1000.f;
        _frameTimeAccum += _frameTimes[_frameTimeIndex];
        _frameTimeAverage = _frameTimeAccum / FRAME_TIME_HISTORY_SIZE;
        _frameTimeAverages[_frameTimeIndex] = _frameTimeAverage;
        _frameTimeIndex = (_frameTimeIndex + 1) % FRAME_TIME_HISTORY_SIZE;
        _frameTimeAverageCount = std::min(_frameTimeAverageCount + 1, FRAME_TIME_HISTORY_SIZE);
        _maxFrameTime = std::max(_maxFrameTime, _frameTimeAverage + Config::TARGET_FRAME_RATE / 1000.f);
    }

    void SolutionExplorerWindow::printCameraNode(ProjectManager* projectManager, Camera* const camera) const {
        if (camera == nullptr) {
            return;
        }

        constexpr ImGuiTreeNodeFlags node_flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (_filter.PassFilter(camera->resourceName().c_str())) {
            const bool selected = Attorney::EditorSolutionExplorerWindow::getSelectedCamera(_parent) == camera;
            if (ImGui::TreeNodeEx((void*)(intptr_t)camera->getGUID(), selected ? (node_flags | ImGuiTreeNodeFlags_Selected) : node_flags, "%s %s", ICON_FK_CAMERA, camera->resourceName().c_str())) {
                if (ImGui::IsItemClicked()) {
                    if (projectManager->resetSelection(0, false)) {
                        if (Attorney::EditorSolutionExplorerWindow::getSelectedCamera(_parent) == camera) {
                            Attorney::EditorSolutionExplorerWindow::setSelectedCamera(_parent, nullptr);
                        } else {
                            Attorney::EditorSolutionExplorerWindow::setSelectedCamera(_parent, camera);
                        }
                    }
                }

                ImGui::TreePop();
            }
        }
    }

    void SolutionExplorerWindow::drawContextMenu(SceneGraphNode* sgn) {
        if (ImGui::BeginPopupContextItem("Context menu")) {
            const SceneNode& node = sgn->getNode();
            const bool isSubMesh = node.type() == SceneNodeType::TYPE_SUBMESH;
            const bool isRoot = sgn->parent() == nullptr;

            ImGui::TextUnformatted(Util::StringFormat("{} [{}]", getIconForNode(sgn), sgn->name()).c_str());
            ImGui::Separator();
            // Reset restores local transforms, not parents, so a reparent made while playing could not be undone by Stop
            const bool simulationPlaying = _parent.simulationState() == SimulationState::PLAYING;
            // Scene loading finds a generated node under the parent that generated it (SceneGraphNode::findGeneratedChild)
            const bool isGenerated = sgn->generated();
            const bool reparentBlocked = isSubMesh || isGenerated || simulationPlaying;
            if ( reparentBlocked )
            {
                ImGui::BeginDisabled();
            }
            if (ImGui::Selectable(ICON_FK_USERS" Change Parent")) {
                _childNodeGUID           = sgn->getGUID();
                _reparentSelectRequested = true;
            }
            if ( reparentBlocked )
            {
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip( isSubMesh     ? "Can't re-parent sub-meshes!"
                                       : isGenerated ? "Can't re-parent nodes that a model generates!"
                                                     : "Pause or stop the simulation to re-parent nodes" );
                }
            }
            ImGui::BeginDisabled( simulationPlaying );
            if (ImGui::Selectable(ICON_FK_CHILD"  Add Child")) {
                g_particleSettings = {};

                g_nodeDescriptor = {};
                Util::StringFormatTo( g_nodeDescriptor._name, "New_Child_Node_{}", sgn->getGUID());
                g_nodeDescriptor._componentMask = to_U32(ComponentType::TRANSFORM);
                g_currentNodeType = SceneNodeType::TYPE_TRANSFORM;
                _parentNodeGUID                 = sgn->getGUID();
            }
            ImGui::EndDisabled();
            if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "Pause or stop the simulation to add nodes" );
            }
            ImGui::Separator();

            if (ImGui::Selectable(ICON_FK_LOCATION_ARROW"  Go To")) {
                goToNode(sgn);
            }
            ImGui::Separator();

            if (ImGui::Selectable(ICON_FK_FLOPPY_O"  Save Changes")) {
                saveNode(sgn);
            }
            if (ImGui::Selectable(ICON_FK_FILE"  Load from file")) {
                loadNode(sgn);
            }
            ImGui::NewLine();
            ImGui::Separator();
            const bool removeBlocked = isRoot || isGenerated || simulationPlaying;
            if ( removeBlocked )
            {
                ImGui::BeginDisabled();
            }
            if (ImGui::Selectable(ICON_FK_TRASH"  Remove")) {
                _nodeToRemove = sgn->getGUID();
            }
            if ( removeBlocked )
            {
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip( isRoot        ? "Can't remove the root node!"
                                       : isGenerated ? "Can't remove nodes that a model generates!"
                                                     : "Pause or stop the simulation to remove nodes" );
                }
            }
            ImGui::EndPopup();
        }
    }

    bool SolutionExplorerWindow::nodeHasChildrenInView(const SceneGraphNode* sgn) const
    {
        const SceneGraphNode::ChildContainer& children = sgn->getChildren();
        SharedLock<SharedMutex> r_lock(children._lock);
        const U32 childCount = children._count;
        for (U32 i = 0u; i < childCount; ++i)
        {
            if (Attorney::EditorSolutionExplorerWindow::isNodeInView(_parent, *children._data[i]) ||
                nodeHasChildrenInView(children._data[i]))
            {
                return true;
            }
        }

        return  false;
    }

    void SolutionExplorerWindow::printSceneGraphNode(ProjectManager* projectManager,
                                                     SceneGraphNode* sgn,
                                                     const I32 nodeIDX,
                                                     const bool open,
                                                     const bool secondaryView,
                                                     const bool modifierPressed)
    {
        ImGuiTreeNodeFlags node_flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
                                        //Conflicts with "Teleport to node on double click"
                                        // | ImGuiTreeNodeFlags_OpenOnDoubleClick;
            const bool wasSelected = secondaryView ? _tempParentGUID == sgn->getGUID() : sgn->hasFlag(SceneGraphNode::Flags::SELECTED);

        if (sgn->hasFlag(SceneGraphNode::Flags::SELECTED))
        {
            Attorney::EditorGeneralWidget::setPreviewNode(_parent, sgn);
        }

        if (open) {
            node_flags |= ImGuiTreeNodeFlags_DefaultOpen;
        }
        if (wasSelected) {
            node_flags |= ImGuiTreeNodeFlags_Selected;
        }

        if (sgn->getChildren()._count == 0u)
        {
            SharedLock<SharedMutex> r_lock(sgn->getChildren()._lock);
            if (sgn->getChildren()._count == 0u)
            {
                node_flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet;
            }
        }

        const auto printNode = [&](const char* icon)
        {
            if (s_onlyVisibleNodes && !Attorney::EditorSolutionExplorerWindow::isNodeInView(_parent, *sgn))
            {
                if (!sgn->hasFlag(SceneGraphNode::Flags::IS_CONTAINER) || !nodeHasChildrenInView(sgn))
                {
                    return false;
                }
            }
            const bool isHovered = sgn->hasFlag(SceneGraphNode::Flags::HOVERED);

            const bool isRoot = sgn->parent() == nullptr;
            const bool nodeOpen = ImGui::TreeNodeEx((void*)(intptr_t)sgn->getGUID(),
                                                    node_flags,
                                                    "%s [%d] %s %s %s",
                                                    icon == nullptr ? ICON_FK_QUESTION : icon,
                                                    nodeIDX,
                                                    sgn->name().c_str(), 
                                                    (modifierPressed && !isRoot) ? ICON_FK_CHECK_SQUARE_O : "",
                                                    (wasSelected ? ICON_FK_CHEVRON_CIRCLE_LEFT : isHovered ? ICON_FK_CHEVRON_LEFT : ""));
            
            if (!secondaryView && wasSelected)
            {
                drawContextMenu(sgn);
            }

            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            {
                if (secondaryView)
                {
                    _tempParentGUID = sgn->getGUID();
                }
                else
                {
                    const bool parentSelected = !isRoot && sgn->parent()->hasFlag(SceneGraphNode::Flags::SELECTED);
                    if (modifierPressed || projectManager->resetSelection(0, false))
                    {
                        bool childrenSelected = false;

                        {
                            SharedLock<SharedMutex> r_lock(sgn->getChildren()._lock);
                            childrenSelected = sgn->getChildren()._count > 0u && sgn->getChildren().getChild(0u)->hasFlag(SceneGraphNode::Flags::SELECTED);
                        }

                        if (!wasSelected || parentSelected || childrenSelected)
                        {
                            projectManager->setSelected(0, { sgn }, wasSelected);
                        }
                        Attorney::EditorSolutionExplorerWindow::setSelectedCamera(_parent, nullptr);
                    }
                }
            }

            if (!secondaryView && ImGui::IsMouseDoubleClicked(0) && ImGui::IsItemHovered(ImGuiHoveredFlags_None))
            {
                goToNode(sgn);
            }
            return nodeOpen;
        };

        if (_filter.Filters.empty())
        {
            if (printNode(getIconForNode(sgn)))
            {
                const SceneGraphNode::ChildContainer& children = sgn->getChildren();
                SharedLock<SharedMutex> r_lock(children._lock);
                const U32 childCount = children._count;
                for (U32 i = 0u; i < childCount; ++i)
                {
                    printSceneGraphNode(projectManager, children._data[i], i, false, secondaryView, modifierPressed);
                }
                ImGui::TreePop();
            }
        }
        else
        {
            bool nodeOpen = false;
            if (_filter.PassFilter(sgn->name().c_str()))
            {
                nodeOpen = printNode(getIconForNode(sgn));
            }
            const SceneGraphNode::ChildContainer& children = sgn->getChildren();
            SharedLock<SharedMutex> r_lock(children._lock);
            const U32 childCount = children._count;
            for (U32 i = 0u; i < childCount; ++i)
            {
                printSceneGraphNode(projectManager, children._data[i], i, false, secondaryView, modifierPressed);
            }
            if (nodeOpen)
            {
                ImGui::TreePop();
            }
        }
    }

    void SolutionExplorerWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        ProjectManager* projectManager = context().kernel().projectManager().get();
        Scene* activeScene = projectManager->activeProject()->getActiveScene();

        const bool sceneValid = activeScene->getState() == ResourceState::RES_LOADED;

        if (_content == Content::Diagnostics)
        {
            sampleFrameTime();
            drawDiagnostics(activeScene);
            return;
        }

        Attorney::EditorGeneralWidget::setPreviewNode(_parent, nullptr);
        drawHierarchy(projectManager, activeScene, sceneValid);

        drawRemoveNodeDialog();
        drawAddNodeDialog();
        drawChangeParentWindow();
        drawReparentNodeDialog();
    }

    void SolutionExplorerWindow::drawHierarchy(ProjectManager* projectManager, Scene* activeScene, const bool sceneValid)
    {
        const bool lockExplorer = !sceneValid || Attorney::EditorSolutionExplorerWindow::lockSolutionExplorer(_parent);
        const ImGuiContext& imguiContext = Attorney::EditorGeneralWidget::getImGuiContext(_context.editor(), Editor::ImGuiContextType::Editor);
        const bool modifierPressed = imguiContext.IO.KeyShift;
        if (lockExplorer)
        {
            ImGui::BeginDisabled();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ICON_FK_SEARCH);
        ImGui::SameLine();
        ImGui::PushID("GraphSearchFilter");
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 visibilityToggleWidth = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(ICON_FK_EYE).x;
        Util::DrawTextFilter(_filter, "##FindNode", std::max(1.f, ImGui::GetContentRegionAvail().x - visibilityToggleWidth - style.ItemSpacing.x));
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Find node");
        }
        ImGui::PopID();
        ImGui::SameLine();
        ImGui::Checkbox(ICON_FK_EYE, &s_onlyVisibleNodes);
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Only visible nodes");
        }
        ImGui::BeginChild("SceneGraph", ImVec2(0.f, 0.f), true, ImGuiWindowFlags_HorizontalScrollbar);

        if (ImGui::TreeNodeEx(activeScene->resourceName().c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s%s", ICON_FK_HOME, activeScene->resourceName().c_str()))
        {
            if ( sceneValid )
            {

                ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, ImGui::GetFontSize() * 3); // Increase spacing to differentiate leaves from expanded contents.

                // UI-only group: the cameras are not scene graph nodes and the group never changes the scene graph.
                std::array<Camera*, 2u + Config::MAX_LOCAL_PLAYER_COUNT> cameras{};
                size_t cameraCount = 0u;
                size_t visibleCameraCount = 0u;
                const auto addCamera = [&](Camera* camera)
                {
                    if (camera != nullptr)
                    {
                        cameras[cameraCount++] = camera;
                        visibleCameraCount += _filter.PassFilter(camera->resourceName().c_str()) ? 1u : 0u;
                    }
                };
                addCamera(_parent.editorCamera());
                addCamera(_parent.nodePreviewCamera());
                for (PlayerIndex i = 0; i < static_cast<PlayerIndex>(Config::MAX_LOCAL_PLAYER_COUNT); ++i)
                {
                    addCamera(Attorney::ProjectManagerCameraAccessor::playerCamera(projectManager, i, true));
                }

                if (visibleCameraCount > 0u)
                {
                    if (ImGui::TreeNodeEx("##CamerasGroup", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth, "%s Cameras (%zu)", ICON_FK_CAMERA, cameraCount))
                    {
                        for (size_t i = 0u; i < cameraCount; ++i)
                        {
                            printCameraNode(projectManager, cameras[i]);
                        }
                        ImGui::TreePop();
                    }
                }
                {
                    PROFILE_SCOPE("Print SceneGraph", Profiler::Category::GUI);
                    SceneGraphNode* root = activeScene->sceneGraph()->getRoot();
                    printSceneGraphNode(projectManager, root, 0, true, false, modifierPressed);
                }
                ImGui::PopStyleVar();
            }

            ImGui::TreePop();
        }

        ImGui::EndChild();
        if (lockExplorer)
        {
            ImGui::EndDisabled();
        }
    }

    void SolutionExplorerWindow::drawDiagnostics(Scene* activeScene)
    {
        if (!ImGui::BeginChild("DiagnosticsContent", ImVec2(0.f, 0.f)))
        {
            releasePerformanceQueries();
            ImGui::EndChild();
            return;
        }
        ImGui::PushItemWidth(-1);
        {
            Str<64> overlay;
            Util::StringFormatTo(overlay, "{:.3f} ms/frame ({:.1f} FPS)", _frameTimeAverage, _frameTimeAverage > 0.01f ? 1000.0f / _frameTimeAverage : 0.0f);
            ImGui::PlotHistogram("##FPSHistogram",
                                 _frameTimeAverages.data(),
                                 _frameTimeAverageCount,
                                 _frameTimeAverageCount == FRAME_TIME_HISTORY_SIZE ? _frameTimeIndex : 0,
                                 overlay.c_str(),
                                 0.0f,
                                 _maxFrameTime,
                                 ImVec2(0.f, ImGui::GetFontSize() * 4.f));
        }
        ImGui::PopItemWidth();

        drawFrameRateLimit();
        ImGui::Separator();

        if (ImGui::CollapsingHeader(ICON_FK_TACHOMETER" Performance Stats"))
        {
            PROFILE_SCOPE("Get/Print Performance Stats", Profiler::Category::GUI);
            if (!context().gfx().queryPerformanceStats())
            {
                _panelEnabledPerformanceStats = true;
                context().gfx().queryPerformanceStats(true);
            }
            const auto& rpm = _context.kernel().renderPassManager();

            struct StageColumn
            {
                RenderStage stage;
                const char* label;
            };
            static constexpr StageColumn columns[] = {
                { RenderStage::DISPLAY, "Display" },
                { RenderStage::SHADOW, "Shadows" },
                { RenderStage::REFLECTION, "Reflections" },
                { RenderStage::REFRACTION, "Refractions" },
                { RenderStage::NODE_PREVIEW, "Preview" }
            };
            static_assert( std::size( columns ) == to_base( RenderStage::COUNT ) );
            static_assert( []()
            {
                std::array<bool, std::size( columns )> seen{};
                for ( const auto& column : columns )
                {
                    if ( std::exchange( seen[to_base( column.stage )], true ) )
                    {
                        return false;
                    }
                }
                return true;
            }(), "Each render stage must appear exactly once in Performance Stats" );

            static std::array<I32, std::size( columns )> maxDrawCallCount{};

            static PerformanceMetrics perfMetrics{};

            {
                const PerformanceMetrics& perfMetricsSource = context().gfx().getPerformanceMetrics();
                perfMetrics._gpuTimeInMS             =       (perfMetrics._gpuTimeInMS * 0.99f + perfMetricsSource._gpuTimeInMS * 0.01f);
                perfMetrics._verticesSubmitted       = to_U64(perfMetrics._verticesSubmitted * 0.99f + perfMetricsSource._verticesSubmitted * 0.01f);
                perfMetrics._primitivesGenerated     = to_U64(perfMetrics._primitivesGenerated * 0.99f + perfMetricsSource._primitivesGenerated * 0.01f);
                perfMetrics._tessellationPatches     = to_U64(perfMetrics._tessellationPatches * 0.99f + perfMetricsSource._tessellationPatches * 0.01f);
                perfMetrics._tessellationInvocations = to_U64(perfMetrics._tessellationInvocations * 0.99f + perfMetricsSource._tessellationInvocations * 0.01f);

                // This data should be stable
                perfMetrics._generatedRenderTargetCount = perfMetricsSource._generatedRenderTargetCount;
                perfMetrics._queuedGPUFrames = perfMetricsSource._queuedGPUFrames;
                perfMetrics._syncObjectsInFlight[0] = perfMetricsSource._syncObjectsInFlight[0];
                perfMetrics._syncObjectsInFlight[1] = perfMetricsSource._syncObjectsInFlight[1];
                perfMetrics._syncObjectsInFlight[2] = perfMetricsSource._syncObjectsInFlight[2];
                perfMetrics._scratchBufferQueueUsage[0] = perfMetricsSource._scratchBufferQueueUsage[0];
                perfMetrics._scratchBufferQueueUsage[1] = perfMetricsSource._scratchBufferQueueUsage[1];
                perfMetrics._uniformBufferVRAMUsage = perfMetricsSource._uniformBufferVRAMUsage;
                perfMetrics._bufferVRAMUsage.store( perfMetricsSource._bufferVRAMUsage.load( std::memory_order_relaxed ), std::memory_order_relaxed );
                perfMetrics._gpuBufferCount.store( perfMetricsSource._gpuBufferCount.load( std::memory_order_relaxed ), std::memory_order_relaxed );
            }
            const uint4& cullCount = context().gfx().lastCullCount();
            static U32 cachedSyncCount[3]{};
            static U32 cachedCamWrites[2]{};
            if (_frameTimeIndex % 2 == 0)
            {
                std::memcpy(cachedSyncCount, perfMetrics._syncObjectsInFlight, 3 * sizeof(U32));
                std::memcpy(cachedCamWrites, perfMetrics._scratchBufferQueueUsage, 2 * sizeof(U32));
                _maxLocksInFlight = std::max(cachedSyncCount[0], _maxLocksInFlight);
            }

            ImGui::NewLine();
            F32 columnWidth = ImGui::CalcTextSize("Data").x;
            for (const auto& column : columns)
            {
                columnWidth = std::max(columnWidth, ImGui::CalcTextSize(column.label).x);
            }
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 gridWidth = (columnWidth + style.ItemSpacing.x * 2.f) * to_F32(std::size(columns) + 1u);
            ImGui::SetNextWindowContentSize(ImVec2(gridWidth > ImGui::GetContentRegionAvail().x ? gridWidth : 0.f, 0.f));
            ImGui::BeginChild("StageStatistics", ImVec2(0.f, ImGui::GetTextLineHeightWithSpacing() * 4.f + style.ScrollbarSize + style.WindowPadding.y * 2.f),
                              false, ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::Columns( to_I32( std::size( columns ) + 1u ), "draw_call_columns" );
            ImGui::Separator();

            ImGui::TextUnformatted( "Data" );
            ImGui::NextColumn();
            for ( const auto& column : columns )
            {
                ImGui::TextUnformatted( column.label );
                ImGui::NextColumn();
            }
            ImGui::Separator();

            static bool maxCalls = false;
            if (maxCalls)
            {
                ImGui::Text(ICON_FK_PENCIL" (Max)");
            }
            else
            {
                ImGui::Text(ICON_FK_PENCIL);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "Recorded draw commands for this stage. Click to toggle current and peak counts." );
            }
            if (ImGui::IsItemClicked())
            {
                maxCalls = !maxCalls;
            }
            ImGui::NextColumn();

            for ( const auto& column : columns )
            {
                const I32 current = rpm->drawCallCount( column.stage );
                I32& peak = maxDrawCallCount[to_base( column.stage )];
                peak = std::max( current, peak );
                ImGui::Text( "%d", maxCalls ? peak : current );
                if ( ImGui::IsItemHovered() )
                {
                    ImGui::SetTooltip( maxCalls ? "Current calls: %d" : "Max calls: %d", maxCalls ? current : peak );
                }
                ImGui::NextColumn();
            }

            ImGui::Text(ICON_FK_EYE);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "Render-bin entries for the last view of each stage, before GPU occlusion culling." );
            }
            ImGui::NextColumn();

            for ( const auto& column : columns )
            {
                ImGui::Text( "%u", rpm->getLastTotalBinSize( column.stage ) );
                ImGui::NextColumn();
            }

            ImGui::Columns(1);
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::NewLine();
            bool enableHiZ = context().gfx().enableOcclusionCulling();
            ImGui::PushID("ToggleHiZCheckBox");
            if (ImGui::Checkbox("", &enableHiZ))
            {
                context().gfx().enableOcclusionCulling(enableHiZ);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Enable / Disable GPU Hi-Z occlusion culling");
            }
            ImGui::PopID();
            ImGui::SameLine();
            ImGui::Text("HiZ Cull Counts: %d | %d | %d | %d", cullCount.x, cullCount.y, cullCount.z, cullCount.w);
            
            ImGui::NewLine();
            ImGui::Text("GPU Frame Time: %.2f ms", perfMetrics._gpuTimeInMS);
            ImGui::NewLine();

            static Time::MainThreadTimings::Report mainThread{};
            constexpr U32 mainThreadRefreshFrames = 16u;
            if (_frameTimeIndex % mainThreadRefreshFrames == 0u)
            {
                mainThread = context().kernel().mainThreadTimings().report();
            }
            ImGui::Text("Main Thread: %.2f ms (99%%: %.2f ms)", mainThread._frame._medianMS, mainThread._frame._p99MS);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Median over the last %u frames, then the time 99%% of them stay under.", mainThread._frameCount);
            }
            ImGui::Indent();
            for (size_t i = 0u; i < mainThread._phases.size(); ++i)
            {
                ImGui::Text("%s: %.2f ms (99%%: %.2f ms)", Time::Names::mainThreadPhase[i], mainThread._phases[i]._medianMS, mainThread._phases[i]._p99MS);
            }
            ImGui::Unindent();
            if (mainThread._inputAgeCount > 0u)
            {
                ImGui::Text("Input Age: %.2f ms (99%%: %.2f ms)", mainThread._inputAge._medianMS, mainThread._inputAge._p99MS);
            }
            else
            {
                ImGui::TextUnformatted("Input Age: not available");
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Time from reading the input a frame uses until the GPU finishes that frame.");
            }
            bool lowLatency = context().gfx().framesInFlight() <= Config::LOW_LATENCY_FRAMES_IN_FLIGHT;
            if ( ImGui::Checkbox( "Low Latency", &lowLatency ) )
            {
                context().gfx().framesInFlight( lowLatency ? Config::LOW_LATENCY_FRAMES_IN_FLIGHT : Config::MAX_FRAMES_IN_FLIGHT );
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "Lets at most one frame wait for the GPU, so input reaches the screen sooner. Can lower the frame rate.\n"
                                   "Lasts until another project loads. The project's config.xml sets the default (lowLatency)." );
            }
            ImGui::NewLine();
            bool pipelineStats = context().gfx().queryPipelineStatistics();
            if (!pipelineStats)
            {
                _panelEnabledPipelineStats = false;
            }
            const bool externallyEnabledPipelineStats = pipelineStats && !_panelEnabledPipelineStats;
            ImGui::BeginDisabled(externallyEnabledPipelineStats);
            if (ImGui::Checkbox("Pipeline Statistics", &pipelineStats))
            {
                _panelEnabledPipelineStats = pipelineStats;
                context().gfx().queryPipelineStatistics(pipelineStats);
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            {
                ImGui::SetTooltip(externallyEnabledPipelineStats
                    ? "Pipeline statistics are requested outside this panel."
                    : "Query vertex/primitive/tessellation counts (OpenGL only). Very expensive: can multiply GPU frame time.");
            }
            ImGui::Text("Submitted Vertices: %s", Util::commaprint(perfMetrics._verticesSubmitted));
            ImGui::NewLine();
            ImGui::Text("Primitves Generated: %s", Util::commaprint(perfMetrics._primitivesGenerated));
            ImGui::NewLine();
            ImGui::Text("Tessellation Patches: %s", Util::commaprint(perfMetrics._tessellationPatches));
            ImGui::NewLine();
            ImGui::Text("Tessellation Invocations: %s", Util::commaprint(perfMetrics._tessellationInvocations));
            ImGui::NewLine();
            ImGui::Text("Generated Render Targets: %d", perfMetrics._generatedRenderTargetCount);
            ImGui::NewLine();
            ImGui::Text("Queued GPU Frames: %d", perfMetrics._queuedGPUFrames);
            ImGui::NewLine();  
            ImGui::Text("Shader uniform upload arena allocation: %.2f KiB", (perfMetrics._uniformBufferVRAMUsage / 1024.f));
            ImGui::NewLine();
            ImGui::Text("Total buffers VRAM usage: %.2f Mb", (perfMetrics._bufferVRAMUsage.load( std::memory_order_relaxed ) / 1024.f / 1024.f));
            ImGui::NewLine();
            ImGui::Text("Buffer objects in flight: %zu", perfMetrics._gpuBufferCount.load( std::memory_order_relaxed ));
            ImGui::NewLine();
            ImGui::Text("Sync objects in flight : %d / %d / %d   Max: %d", cachedSyncCount[0], cachedSyncCount[1], cachedSyncCount[2], _maxLocksInFlight);

            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("[ Current Frame - 2 ] / [ Current Frame - 1] / [ Current Frame ]");
            }

            ImGui::Text("Cam Buffer Writes: %d | Render Buffer Writes: %d", cachedCamWrites[0], cachedCamWrites[1]);

            ImGui::NewLine();
            ImGui::Separator();
            ImGui::NewLine();
        }
        else
        {
            releasePerformanceQueries();
        }

        if (ImGui::CollapsingHeader("Physics", ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            // Session-only: deliberately does not touch Configuration::Runtime::simSpeed.
            F32 simSpeed = context().pfx().simulationSpeed();
            ImGui::TextUnformatted("Simulation speed");
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 resetWidth = ImGui::CalcTextSize("1x").x + style.FramePadding.x * 2.f;
            const F32 speedWidth = std::max(1.f, ImGui::GetContentRegionAvail().x - resetWidth - style.ItemSpacing.x);
            const bool showSteps = speedWidth >= ImGui::GetFrameHeight() * 2.f + ImGui::CalcTextSize("0.00").x + style.ItemInnerSpacing.x * 2.f;
            ImGui::SetNextItemWidth(speedWidth);
            const bool entered = Util::InputFloat("##SimulationSpeed", &simSpeed, showSteps ? 0.1f : 0.f, showSteps ? 1.0f : 0.f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue);
            const bool committed = entered || ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Physics-only speed multiplier (does not affect the game clock).\n0 pauses physics, 1 is real-time.\nHigh values increase physics cost.");
            }
            if (committed && std::isfinite(simSpeed))
            {
                context().pfx().updateTimeStep(simSpeed);
            }
            ImGui::SameLine();
            if (ImGui::Button("1x"))
            {
                context().pfx().updateTimeStep(1.f);
            }
        }

        if (ImGui::CollapsingHeader( ICON_FK_SUN_O " / " ICON_FK_MOON_O " Day/Night Settings", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 labelWidth = std::max(ImGui::CalcTextSize("Longitude").x, ImGui::CalcTextSize("Time factor").x);
            ImGui::PushItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - labelWidth - style.ItemInnerSpacing.x));
            bool dayNightEnabled = activeScene->dayNightCycleEnabled();
            const char* cycleLabel = ImGui::GetContentRegionAvail().x >= ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize("Enable day/night cycle").x
                                   ? "Enable day/night cycle###DayNightCycle" : "Day/night###DayNightCycle";
            if (ImGui::Checkbox(cycleLabel, &dayNightEnabled))
            {
                activeScene->dayNightCycleEnabled(dayNightEnabled);
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges(_context.editor());
            }

            ImGui::Text(ICON_FK_CLOCK_O" Time of Day:");
            SimpleTime time = activeScene->getTimeOfDay();
            SimpleLocation location = activeScene->getGeographicLocation();

            constexpr U8 min = 0u;
            constexpr U8 maxHour = 23u;
            constexpr U8 maxMinute = 59u;

            const bool hourChanged = Util::SliderScalar("Hour", ImGuiDataType_U8, &time._hour, &min, &maxHour, "%02d");
            const bool minutesChanged = Util::SliderScalar("Minute", ImGuiDataType_U8, &time._minutes, &min, &maxMinute, "%02d");
            if (hourChanged || minutesChanged)
            {
                activeScene->setTimeOfDay(time);
                Attorney::EditorGeneralWidget::OnSceneDefaultEdited( _context.editor(),
                                                                     hourChanged ? SceneDefaultsField::TIME_HOUR
                                                                                 : SceneDefaultsField::TIME_MINUTE );
            }

            SimpleDate date = activeScene->getSunDate();
            constexpr U8 minDate = 1u;
            constexpr U8 maxDay = 31u;
            constexpr U8 maxMonth = 12u;
            const bool dayChanged = Util::SliderScalar("Day", ImGuiDataType_U8, &date._day, &minDate, &maxDay, "%02d");
            const bool monthChanged = Util::SliderScalar("Month", ImGuiDataType_U8, &date._month, &minDate, &maxMonth, "%02d");
            if (dayChanged || monthChanged)
            {
                activeScene->setSunDate(date);
                Attorney::EditorGeneralWidget::OnSceneDefaultEdited( _context.editor(),
                                                                     dayChanged ? SceneDefaultsField::SUN_DAY
                                                                                : SceneDefaultsField::SUN_MONTH );
            }
            F32 timeFactor = activeScene->getDayNightCycleTimeFactor();
            if (Util::InputFloat("Time factor", &timeFactor))
            {
                activeScene->setDayNightCycleTimeFactor(CLAMPED(timeFactor, -500.f, 500.f));
                Attorney::EditorGeneralWidget::OnSceneDefaultEdited( _context.editor(),
                                                                     SceneDefaultsField::DAY_NIGHT_SPEED_FACTOR );
            }

            ImGui::Text(ICON_FK_GLOBE_W" Global positioning:");
            const bool latitudeChanged = Util::SliderFloat("Latitude", &location._latitude, -90.f, 90.f, "%.6f");
            const bool longitudeChanged = Util::SliderFloat("Longitude", &location._longitude, -180.f, 180.f, "%.6f");
            if (latitudeChanged || longitudeChanged)
            {
                activeScene->setGeographicLocation(location);
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges(_context.editor());
            }

            if ( ImGui::CollapsingHeader( "Day/Night details", ImGuiTreeNodeFlags_SpanAvailWidth ) )
            {
                const SunInfo sun = activeScene->getCurrentSunDetails();
                const float3 sunPosition = activeScene->getSunPosition();
                const float3 sunDirection = activeScene->getSunDirection();

                const Angle::DEGREES_F sunAltitude = Angle::to_DEGREES( sun.altitude );
                const Angle::DEGREES_F sunAzimuth  = Angle::to_DEGREES( sun.azimuth );
                const Angle::DEGREES_F twilightDegrees{ -18.f };
                const Angle::DEGREES_F sunriseAzimuth{ 70.f };
                const Angle::DEGREES_F sunsetAzimuth{ 280.f };
                const bool isNight = sunAltitude < twilightDegrees;
                const bool isTwilight = IS_IN_RANGE_INCLUSIVE( sunAltitude, twilightDegrees, Angle::DEGREES_F{0.f} );
                const bool isDawn = isTwilight && sunAzimuth < sunriseAzimuth;
                const bool isDusk = isTwilight && sunAzimuth > sunsetAzimuth;

                {
                    ImGui::TextWrapped(ICON_FK_CLOCK_O" Sunset: %02d:%02d | Sunrise: %02d:%02d | Noon: %02d:%02d",
                                       sun.sunsetTime._hour, sun.sunsetTime._minutes,
                                       sun.sunriseTime._hour, sun.sunriseTime._minutes,
                                       sun.noonTime._hour, sun.noonTime._minutes);
                }
                {
                    ImGui::TextWrapped(ICON_FK_SUN_O" Sun Pos|Dir: (%1.2f, %1.2f, %1.2f) | (%1.2f, %1.2f, %1.2f)", sunPosition.x, sunPosition.y,sunPosition.z, sunDirection.x, sunDirection.y, sunDirection.z);
                }
                {
                    ImGui::TextWrapped(ICON_FK_SUN_O" Sun altitude | Max altitude : (%3.2f | %3.2f) degrees", sunAltitude.value, sun.altitudeMax.value);
                }
                {
                    ImGui::TextWrapped(ICON_FK_SUN_O" Sun azimuth | Declination : (%3.2f | %3.2f) degrees", sunAzimuth.value, sun.declination.value);
                }
                {
                    ImGui::TextWrapped(ICON_FK_MOON_O" Time of day: %s", isNight ? "Night" : isDawn ? "Dawn" : isDusk ? "Dusk" : "Day");
                }
            }
            ImGui::PopItemWidth();
        }
        ImGui::EndChild();
    }

    void SolutionExplorerWindow::drawFrameRateLimit()
    {
        I16& configuredLimit = context().config().runtime.frameRateLimit;
        _frameRateLimitState.observe(configuredLimit);
        bool limitEnabled = configuredLimit > 0;
        bool configChanged = false;

        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 availableWidth = ImGui::GetContentRegionAvail().x;
        const F32 numberWidth = ImGui::CalcTextSize("888").x + style.FramePadding.x * 2.f;
        const F32 spacing = style.ItemSpacing.x;
        const F32 minimumSliderWidth = ImGui::GetFontSize() * 2.f;
        const F32 labelBudget = availableWidth - numberWidth - minimumSliderWidth - spacing * 2.f - ImGui::GetFrameHeight() - style.ItemInnerSpacing.x;
        const char* checkboxLabel = labelBudget >= ImGui::CalcTextSize("Limit FPS").x ? "Limit FPS###LimitFPS"
                                  : labelBudget >= ImGui::CalcTextSize("FPS").x ? "FPS###LimitFPS"
                                  : "###LimitFPS";
        if (ImGui::Checkbox(checkboxLabel, &limitEnabled))
        {
            configChanged = _frameRateLimitState.setEnabled(limitEnabled, configuredLimit);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("Limit FPS. Disabling retains the last positive cap for this editor session.");
        }
        const F32 checkboxWidth = ImGui::GetItemRectSize().x;
        ImGui::SameLine(0.f, spacing);
        ImGui::BeginDisabled(!limitEnabled);
        I32 fpsLimit = limitEnabled ? configuredLimit : _frameRateLimitState.lastPositiveLimit();
        ImGui::SetNextItemWidth(std::max(1.f, availableWidth - checkboxWidth - numberWidth - spacing * 2.f));
        if (Util::SliderInt("##FPSLimitSlider", &fpsLimit, FrameRateLimitState::MIN_FPS, FrameRateLimitState::MAX_FPS, "", ImGuiSliderFlags_AlwaysClamp))
        {
            configChanged |= _frameRateLimitState.setValue(fpsLimit, configuredLimit);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("FPS limit: 10-320");
        }
        ImGui::SameLine(0.f, spacing);
        ImGui::SetNextItemWidth(numberWidth);
        fpsLimit = limitEnabled ? configuredLimit : _frameRateLimitState.lastPositiveLimit();
        const bool entered = Util::InputScalar("##FPSLimitValue",                     //label
                                               ImGuiDataType_S32,                     //dataType
                                               &fpsLimit,                             //data
                                               nullptr,                               //step
                                               nullptr,                               //stepFast
                                               nullptr,                               //format
                                               ImGuiInputTextFlags_EnterReturnsTrue); //flags
        if (entered || ImGui::IsItemDeactivatedAfterEdit())
        {
            configChanged |= _frameRateLimitState.setValue(fpsLimit, configuredLimit);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("FPS limit: 10-320. Enter a value and press Enter or leave the field to apply.");
        }
        ImGui::EndDisabled();
        if (configChanged)
        {
            context().config().changed(true);
        }
    }

    void SolutionExplorerWindow::drawRemoveNodeDialog()
    {
        if (_nodeToRemove == -1)
        {
            return;
        }

        Util::OpenCenteredPopup("Confirm Remove");

        if (ImGui::BeginPopupModal("Confirm Remove", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text("Are you sure you want remove the selected node [ %zu ]?", _nodeToRemove);
            ImGui::Separator();

            if (Util::CancelButton("Cancel", ImVec2(120, 0)))
            {
                ImGui::CloseCurrentPopup();
                _nodeToRemove = -1;
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            const bool simulationPlaying = _parent.simulationState() == SimulationState::PLAYING;
            ImGui::BeginDisabled( simulationPlaying );
            const bool confirmed = Util::ConfirmButton( "Yes", ImVec2( 120, 0 ) );
            ImGui::EndDisabled();
            if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "Pause or stop the simulation to remove nodes" );
            }
            if ( confirmed )
            {
                ImGui::CloseCurrentPopup();
                Attorney::EditorSolutionExplorerWindow::queueRemoveNode(_parent, _nodeToRemove);
                _nodeToRemove = -1;
            }
            ImGui::EndPopup();
        }
    }

    SceneGraphNode* SolutionExplorerWindow::resolveNode( const I64 guid ) const
    {
        if ( guid == -1 )
        {
            return nullptr;
        }
        ProjectManager* projectManager = context().kernel().projectManager().get();
        Scene*          scene          = projectManager != nullptr && projectManager->activeProject() != nullptr
                                             ? projectManager->activeProject()->getActiveScene()
                                             : nullptr;
        return scene != nullptr ? scene->sceneGraph()->findNodeByGUID( guid ) : nullptr;
    }

    void SolutionExplorerWindow::drawReparentNodeDialog()
    {
        if (!_reparentConfirmRequested)
        {
            return;
        }

        SceneGraphNode* childNode  = resolveNode( _childNodeGUID );
        SceneGraphNode* tempParent = resolveNode( _tempParentGUID );
        if ( childNode == nullptr || tempParent == nullptr || tempParent->simulationSpawned() ||
             childNode->parent() == nullptr )
        {
            Util::OpenCenteredPopup( "Confirm Re-parent" );
            if ( ImGui::BeginPopupModal( "Confirm Re-parent", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            _childNodeGUID            = -1;
            _tempParentGUID           = -1;
            _reparentConfirmRequested = false;
            return;
        }

        Util::OpenCenteredPopup("Confirm Re-parent");

        if (ImGui::BeginPopupModal("Confirm Re-parent", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text( "Are you sure you want change the selected node's [ %s ] parent?", childNode->name().c_str() );
            ImGui::Text( "Old Parent [ %s ] | New Parent [ %s ]",
                         childNode->parent()->name().c_str(),
                         tempParent->name().c_str() );
            ImGui::Separator();

            if (Util::CancelButton("Cancel", ImVec2(120, 0)))
            {
                ImGui::CloseCurrentPopup();
                _reparentConfirmRequested = false;
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            const bool simulationPlaying = _parent.simulationState() == SimulationState::PLAYING;
            ImGui::BeginDisabled( simulationPlaying );
            const bool confirmed = Util::ConfirmButton( "Yes", ImVec2( 120, 0 ) );
            ImGui::EndDisabled();
            if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "Pause or stop the simulation to re-parent nodes" );
            }
            if ( confirmed )
            {
                bool canReparent = childNode != tempParent && childNode->parent() != tempParent;
                for ( const SceneGraphNode* ancestor = tempParent; canReparent && ancestor != nullptr;
                      ancestor                       = ancestor->parent() )
                {
                    canReparent = ancestor != childNode;
                }
                if ( canReparent )
                {
                    childNode->setParent( tempParent, true, true );
                }
                _childNodeGUID  = -1;
                _tempParentGUID = -1;
                ImGui::CloseCurrentPopup();
                _reparentConfirmRequested = false;
            }
            ImGui::EndPopup();
        }
    }

    void SolutionExplorerWindow::drawAddNodeDialog()
    {
        if ( _parentNodeGUID == -1 )
        {
            return;
        }

        SceneGraphNode* parentNode = resolveNode( _parentNodeGUID );
        if ( parentNode == nullptr || parentNode->simulationSpawned() )
        {
            Util::OpenCenteredPopup( "Create New Node" );
            if ( ImGui::BeginPopupModal( "Create New Node", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            _parentNodeGUID = -1;
            return;
        }

        Util::OpenCenteredPopup("Create New Node");

        if (ImGui::BeginPopupModal("Create New Node", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text( "Creating a child node for SGN [ %d ][ %s ]?",
                         parentNode->getGUID(),
                         parentNode->name().c_str() );
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.0f);
            ImGui::BeginChild("Node Properties", ImVec2(0, 400), true, 0);

            static char buf[64];
            ImGui::Text( "Name:" ); ImGui::SameLine();
            if (Util::InputText("##Name:", &buf[0], 61))
            {
                g_nodeDescriptor._name = buf;
            }

            const char* currentType = Names::sceneNodeType[to_base(g_currentNodeType)];
            if (Util::BeginCombo("Node Type", currentType, ImGuiComboFlags_PopupAlignLeft))
            {
                for (U8 t = 0; t < to_U8(SceneNodeType::COUNT); ++t)
                {
                    const SceneNodeType type = static_cast<SceneNodeType>(t);
                    const bool isSelected = g_currentNodeType == type;
                    const bool valid = type != SceneNodeType::TYPE_SKY &&
                                       type != SceneNodeType::TYPE_VEGETATION &&
                                       !Is3DObject(type);

                    if (ImGui::Selectable(Names::sceneNodeType[t], isSelected, valid ? 0 : ImGuiSelectableFlags_Disabled))
                    {
                        g_currentNodeType = type;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::BeginChild("Components", ImVec2(0, 260), true, 0);

            U32& componentMask = g_nodeDescriptor._componentMask;
            if (g_currentNodeType == SceneNodeType::TYPE_WATER || g_currentNodeType == SceneNodeType::TYPE_PARTICLE_EMITTER)
            {
                componentMask |= to_U32(ComponentType::NAVIGATION) | 
                                 to_U32(ComponentType::RIGID_BODY) |
                                 to_U32(ComponentType::RENDERING);
            }
            else if (g_currentNodeType == SceneNodeType::TYPE_INFINITEPLANE)
            {
                componentMask |= to_U32(ComponentType::RENDERING);
            }

            if (g_currentNodeType == SceneNodeType::TYPE_PARTICLE_EMITTER)
            {
                componentMask |= to_U32(ComponentType::SELECTION);
            }

            for (auto i = 1u; i < to_base(ComponentType::COUNT) + 1; ++i)
            {
                const U32 componentBit = 1 << i;
                bool required = componentBit == to_U32(ComponentType::TRANSFORM) || 
                                componentBit == to_U32(ComponentType::BOUNDS);

                if (g_currentNodeType == SceneNodeType::TYPE_WATER ||
                    g_currentNodeType == SceneNodeType::TYPE_PARTICLE_EMITTER)
                {
                    required = required ||
                               componentBit == to_U32(ComponentType::NAVIGATION) ||
                               componentBit == to_U32(ComponentType::RIGID_BODY) ||
                               componentBit == to_U32(ComponentType::RENDERING);
                    if (g_currentNodeType == SceneNodeType::TYPE_PARTICLE_EMITTER)
                    {
                        required = required || componentBit == to_U32(ComponentType::SELECTION);
                    }
                }
                else if (g_currentNodeType == SceneNodeType::TYPE_INFINITEPLANE)
                {
                    required = required || componentBit == to_U32(ComponentType::RENDERING);
                }

                const bool invalid = componentBit == to_U32(ComponentType::INVERSE_KINEMATICS) ||
                                     componentBit == to_U32(ComponentType::ANIMATION) ||
                                     componentBit == to_U32(ComponentType::RAGDOLL);
                if (required || invalid)
                {
                    ImGui::BeginDisabled();
                }

                bool componentEnabled = componentMask & componentBit;
                const char* compLabel = TypeUtil::ComponentTypeToString(static_cast<ComponentType>(componentBit));
                if (ImGui::Checkbox(compLabel, &componentEnabled))
                {
                    componentMask |= componentBit;
                }
                if (ImGui::IsItemHovered())
                {
                    if (required)
                    {
                        ImGui::SetTooltip("Required component for current node type!");
                    }
                    else if (invalid)
                    {
                        ImGui::SetTooltip("Component type not (yet) supported!");
                    }
                }
                if (required || invalid)
                {
                    ImGui::EndDisabled();
                }
            }

            ImGui::EndChild();
            ImGui::Separator();
            bool nodeDynamic = g_nodeDescriptor._usageContext == NodeUsageContext::NODE_DYNAMIC;
            if (ImGui::Checkbox("Dynamic", &nodeDynamic))
            {
                g_nodeDescriptor._usageContext = nodeDynamic ? NodeUsageContext::NODE_DYNAMIC : NodeUsageContext::NODE_STATIC;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Static or dynamic node? Affects navigation, collision detection and other systems.");
            }

            ImGui::Checkbox("Serializable", &g_nodeDescriptor._serialize);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("State is saved and loaded to and from external files?");
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();

            drawNodeParametersChildWindow();

            if (Util::CancelButton("Cancel", ImVec2(120, 0)))
            {
                ImGui::CloseCurrentPopup();
                _parentNodeGUID = -1;
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();

            const bool particleSettingsValid = g_currentNodeType != SceneNodeType::TYPE_PARTICLE_EMITTER ||
                                               ValidateParticleEmitterSettings(g_particleSettings);
            const bool simulationPlaying = _parent.simulationState() == SimulationState::PLAYING;
            ImGui::BeginDisabled( !particleSettingsValid || simulationPlaying );
            const bool confirmed = Util::ConfirmButton( "Yes", ImVec2( 120, 0 ) );
            ImGui::EndDisabled();
            if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "Pause or stop the simulation to add nodes" );
            }
            if ( confirmed && resolveNode( _parentNodeGUID ) != nullptr && createNode() )
            {
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _context.editor() );
                ImGui::CloseCurrentPopup();
                _parentNodeGUID = -1;
            }
            ImGui::EndPopup();
        }
    }

    void SolutionExplorerWindow::drawNodeParametersChildWindow()
    {
        if (g_currentNodeType == SceneNodeType::TYPE_PARTICLE_EMITTER)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.f);
            ImGui::BeginChild("Type Specific Properties", ImVec2(0, 200), true, 0);
            ImGui::Checkbox("Enabled", &g_particleSettings._enabled);
            Util::InputScalar("Capacity", ImGuiDataType_U32, &g_particleSettings._capacity);
            Util::InputFloat("Emission rate", &g_particleSettings._rate);
            Util::InputScalar("Seed", ImGuiDataType_U32, &g_particleSettings._seed);
            Util::InputScalarN("Lifetime (s)", ImGuiDataType_Float, &g_particleSettings._lifetime.x, 2);
            Util::InputScalarN("Size", ImGuiDataType_Float, &g_particleSettings._size.x, 2);
            std::array<char, 256> texture{};
            eastl::copy(g_particleSettings._texture.begin(), g_particleSettings._texture.end(), texture.begin());
            if (Util::InputText("Texture", texture.data(), texture.size()))
            {
                g_particleSettings._texture = texture.data();
            }
            if (!ValidateParticleEmitterSettings(g_particleSettings))
            {
                ImGui::TextUnformatted("Settings are invalid. Capacity must be 1..32768 and ranges must be positive and ordered.");
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }
    }
    void SolutionExplorerWindow::goToNode(const SceneGraphNode* sgn) const
    {
        Attorney::EditorSolutionExplorerWindow::teleportToNode(_parent, _parent.editorCamera(), sgn);
    }

    void SolutionExplorerWindow::saveNode(const SceneGraphNode* sgn) const
    {
        Attorney::EditorSolutionExplorerWindow::saveNode(_parent, sgn);
    }

    void SolutionExplorerWindow::loadNode(SceneGraphNode* sgn) const
    {
        Attorney::EditorSolutionExplorerWindow::loadNode(_parent, sgn);
    }

    bool SolutionExplorerWindow::createNode()
    {
        switch ( g_currentNodeType )
        {
            case SceneNodeType::TYPE_PARTICLE_EMITTER:
            {
                if (!ValidateParticleEmitterSettings(g_particleSettings))
                {
                    return false;
                }
                ProjectManager* manager = context().kernel().projectManager().get();
                Scene* scene = manager->activeProject()->getActiveScene();
                SceneGraphNode* parentNode = resolveNode( _parentNodeGUID );
                if ( parentNode == nullptr || parentNode->simulationSpawned() )
                {
                    return false;
                }
                g_nodeDescriptor._persistOnReset  = true;
                const SceneGraphNode* emitterNode = scene->addParticleEmitter( g_nodeDescriptor._name.c_str(),
                                                                               g_particleSettings,
                                                                               parentNode,
                                                                               &g_nodeDescriptor );
                if ( emitterNode == nullptr )
                {
                    return false;
                }
                Attorney::EditorGeneralWidget::OnNodeTransformEdited( _context.editor(),
                                                                      *emitterNode,
                                                                      to_base( TransformType::ALL ) );
                g_particleSettings = {};
                return true;
            }
            case SceneNodeType::TYPE_WATER:
            case SceneNodeType::TYPE_INFINITEPLANE:
            case SceneNodeType::TYPE_SPHERE_3D:
            case SceneNodeType::TYPE_BOX_3D:
            case SceneNodeType::TYPE_QUAD_3D:
            case SceneNodeType::TYPE_MESH:
            case SceneNodeType::TYPE_SUBMESH:
            case SceneNodeType::TYPE_TERRAIN:
            case SceneNodeType::TYPE_TRANSFORM:
            case SceneNodeType::TYPE_SKY:
            case SceneNodeType::TYPE_VEGETATION: return true;
            case SceneNodeType::COUNT:
            default: DIVIDE_UNEXPECTED_CALL();
        }
    }

    void SolutionExplorerWindow::drawChangeParentWindow()
    {
        if (_reparentSelectRequested)
        {
            Util::OpenCenteredPopup("Select New Parent");

            if (ImGui::BeginPopupModal("Select New Parent", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                ProjectManager* projectManager = context().kernel().projectManager().get();
                SceneGraphNode* childNode      = resolveNode( _childNodeGUID );
                if ( childNode == nullptr )
                {
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                    _childNodeGUID           = -1;
                    _tempParentGUID          = -1;
                    _reparentSelectRequested = false;
                    return;
                }
                SceneGraphNode* root = projectManager->activeProject()->getActiveScene()->sceneGraph()->getRoot();

                ImGui::Text( "Selecting a new parent for SGN [ %d ][ %s ]?",
                             childNode->getGUID(),
                             childNode->name().c_str() );

                if (ImGui::BeginChild("SceneGraph", ImVec2(0, 400), true, 0))
                {
                    ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, ImGui::GetFontSize() * 3); // Increase spacing to differentiate leaves from expanded contents.
                    printSceneGraphNode(projectManager, root, 0, true, true, false);
                    ImGui::PopStyleVar();

                    ImGui::EndChild();
                }

                if (Util::CancelButton("Cancel", ImVec2(120, 0)))
                {
                    _childNodeGUID  = -1;
                    _tempParentGUID = -1;

                    ImGui::CloseCurrentPopup();
                    _reparentSelectRequested = false;
                }

                ImGui::SameLine();
                if (Util::ConfirmButton("Done", ImVec2(120, 0)))
                {
                    _reparentConfirmRequested = true;

                    ImGui::CloseCurrentPopup();
                    _reparentSelectRequested = false;
                }
                ImGui::EndPopup();
            }
        }
    }
} //namespace Divide
