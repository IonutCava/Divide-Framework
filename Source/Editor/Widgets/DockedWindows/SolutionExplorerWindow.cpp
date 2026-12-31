// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/SolutionExplorerWindow.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Utility/Headers/Localization.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/NodeCreator.h"
#include "Editor/Widgets/Headers/AddNodeMenu.h"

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

#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "ECS/Components/Headers/ScriptComponent.h"
#include "ECS/Components/Headers/UnitComponent.h"

#include <IconsForkAwesome.h>
#include <imgui_internal.h>

namespace Divide {
    namespace {
        bool s_onlyVisibleNodes = false;

        [[nodiscard]] bool IsAncestor(const SceneGraphNode& node, const SceneGraphNode& descendant)
        {
            const SceneGraphNode* parent = descendant.parent();
            while (parent != nullptr && parent != &node)
            {
                parent = parent->parent();
            }
            return parent != nullptr;
        }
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
        if (ImGui::BeginPopupContextItem()) {
            const SceneNode& node = sgn->getNode();
            const bool isSubMesh = node.type() == SceneNodeType::TYPE_SUBMESH;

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
            if (ImGui::Selectable(ImGui::LocalisedIconLabel(ICON_FK_USERS, LOCALE_TEXT("EDITOR_SE_CHANGE_PARENT")).c_str())) {
                _childNodeGUID           = sgn->getGUID();
                _reparentSelectRequested = true;
            }
            if ( reparentBlocked )
            {
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip( "%s", isSubMesh     ? LOCALE_TEXT( "EDITOR_SE_TIP_REPARENT_SUBMESH" )
                                             : isGenerated ? LOCALE_TEXT( "EDITOR_SE_TIP_REPARENT_GENERATED" )
                                                           : LOCALE_TEXT( "EDITOR_SE_TIP_REPARENT_SIM_PLAYING" ) );
                }
            }
            if ( ImGui::BeginMenu( ImGui::LocalisedIconLabel( ICON_FK_PLUS, LOCALE_TEXT( "EDITOR_ADD_NODE_MENU" ), "Add" ).c_str() ) )
            {
                Attorney::EditorGeneralWidget::addNodeMenu( _parent ).drawEntries( sgn );
                ImGui::EndMenu();
            }
            ImGui::Separator();

            if (ImGui::Selectable(ImGui::LocalisedIconLabel(ICON_FK_LOCATION_ARROW, LOCALE_TEXT("EDITOR_SE_GO_TO")).c_str())) {
                goToNode(sgn);
            }
            ImGui::Separator();

            if (ImGui::Selectable(ImGui::LocalisedIconLabel(ICON_FK_FLOPPY_O, LOCALE_TEXT("EDITOR_SE_SAVE_CHANGES")).c_str())) {
                _nodeToSave = sgn;
            }
            if (ImGui::Selectable(ImGui::LocalisedIconLabel(ICON_FK_FILE, LOCALE_TEXT("EDITOR_SE_LOAD_FROM_FILE")).c_str())) {
                _nodeToLoad = sgn;
            }
            ImGui::NewLine();
            ImGui::Separator();
            drawSelectionActions( true ); // The menu only opens on a selected node
            ImGui::EndPopup();
        }
    }

    bool SolutionExplorerWindow::nodeHasChildrenInView(const SceneGraphNode* sgn) const
    {
        using VisitResult = SceneGraphNode::VisitResult;
        return !sgn->visitDescendants( [this]( const SceneGraphNode& node )
        {
            const bool inView = Attorney::EditorSolutionExplorerWindow::isNodeInView( _parent, node );
            return inView ? VisitResult::STOP : VisitResult::CONTINUE;
        } );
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
                const RenderingComponent* rendering = sgn->get<RenderingComponent>();
                const bool isSwitchedOff =
                    rendering != nullptr && !rendering->renderOptionEnabled(RenderingComponent::RenderOptions::IS_VISIBLE);
                const bool canHaveChildrenInView = isSwitchedOff || sgn->hasFlag(SceneGraphNode::Flags::IS_CONTAINER);
                if (!canHaveChildrenInView || !nodeHasChildrenInView(sgn))
                {
                    return false;
                }
            }
            const bool isHovered = sgn->hasFlag(SceneGraphNode::Flags::HOVERED);
            const bool isRenamed = !secondaryView && _renaming._nodeGUID == sgn->getGUID();

            if (!secondaryView && _nodeToReveal != nullptr && IsAncestor(*sgn, *_nodeToReveal))
            {
                ImGui::SetNextItemOpen(true);
            }

            const bool isRoot = sgn->parent() == nullptr;
            const bool isActive = sgn->hasFlag( SceneGraphNode::Flags::ACTIVE );
            const char* chevron = wasSelected ? ICON_FK_CHEVRON_CIRCLE_LEFT : isHovered ? ICON_FK_CHEVRON_LEFT : "";
            ImGui::PushStyleColor( ImGuiCol_Text, ImGui::GetStyleColorVec4( isActive ? ImGuiCol_Text : ImGuiCol_TextDisabled ) );
            const bool nodeOpen = ImGui::TreeNodeEx((void*)(intptr_t)sgn->getGUID(),
                                                    isRenamed ? node_flags & ~ImGuiTreeNodeFlags_SpanAvailWidth : node_flags,
                                                    "%s %s %s %s",
                                                    icon == nullptr ? ICON_FK_QUESTION : icon,
                                                    isRenamed ? "" : sgn->name().c_str(),
                                                    modifierPressed && !isRoot && !isRenamed ? ICON_FK_CHECK_SQUARE_O : "",
                                                    isRenamed ? "" : chevron);
            ImGui::PopStyleColor();
            if ( !isRoot && ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
            {
                ImGui::SetTooltip( isActive ? LOCALE_TEXT( "EDITOR_SE_NODE_TOOLTIP" ) : LOCALE_TEXT( "EDITOR_SE_NODE_TOOLTIP_HIDDEN" ), nodeIDX, sgn->parent()->name().c_str() );
            }

            if (!secondaryView && sgn == _nodeToReveal && !ImGui::IsItemVisible())
            {
                ImGui::SetScrollHereY();
            }

            if (!secondaryView && wasSelected)
            {
                drawContextMenu(sgn);
            }

            const bool rightClicked = !secondaryView && !wasSelected && ImGui::IsItemClicked(ImGuiMouseButton_Right);
            if (rightClicked || (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()))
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
            if (isRenamed)
            {
                drawRenameField(sgn->name().c_str());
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
            drawDiagnostics();
            return;
        }
        if (_content == Content::DayNight)
        {
            drawDayNight(activeScene);
            return;
        }

        drawHierarchy(projectManager, activeScene, sceneValid);

        drawRemoveNodeDialog();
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
        if ( ImGui::Button( ICON_FK_PLUS ) )
        {
            ImGui::OpenPopup( "Add node" );
        }
        if ( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Add a node to the selected node, or to the scene if nothing is selected" );
        }
        if ( ImGui::BeginPopup( "Add node" ) )
        {
            Attorney::EditorGeneralWidget::addNodeMenu( _parent ).drawEntries();
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ICON_FK_SEARCH);
        ImGui::SameLine();
        ImGui::PushID("GraphSearchFilter");
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 visibilityToggleWidth = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(ICON_FK_EYE).x;
        Util::DrawTextFilter(_filter, "##FindNode", std::max(1.f, ImGui::GetContentRegionAvail().x - visibilityToggleWidth - style.ItemSpacing.x));
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_FIND_NODE_TIP"));
        }
        ImGui::PopID();
        ImGui::SameLine();
        ImGui::Checkbox(ICON_FK_EYE, &s_onlyVisibleNodes);
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_ONLY_VISIBLE_TIP"));
        }
        ImGui::BeginChild("SceneGraph", ImVec2(0.f, 0.f), true, ImGuiWindowFlags_HorizontalScrollbar);
        _treeFocused = ImGui::IsWindowFocused();

        if (sceneValid)
        {
            const SceneGraph& sceneGraph = *activeScene->sceneGraph();
            const I64 lastAddedGUID = Attorney::EditorGeneralWidget::nodeCreator(_parent).lastAddedGUID();
            if (std::exchange(_lastAddedGUID, lastAddedGUID) != lastAddedGUID)
            {
                _nodeToReveal = sceneGraph.findNodeByGUID(lastAddedGUID);
            }
            if (_renaming._nodeGUID != -1 && !_renaming._started)
            {
                _nodeToReveal = sceneGraph.findNodeByGUID(_renaming._nodeGUID);
            }
            if (_nodeToReveal != nullptr)
            {
                ImGui::SetNextItemOpen(true);
            }
        }
        if (ImGui::TreeNodeEx(activeScene->resourceName().c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s%s", ICON_FK_HOME, activeScene->resourceName().c_str()))
        {
            if ( sceneValid )
            {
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
                    if (ImGui::TreeNodeEx("##CamerasGroup", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth, LOCALE_TEXT("EDITOR_SE_CAMERAS_GROUP"), ICON_FK_CAMERA, cameraCount))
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
            }

            ImGui::TreePop();
        }
        _nodeToReveal = nullptr;
        // These lock lists of children, which stay locked while the nodes are drawn
        if (const SceneGraphNode* savedNode = std::exchange(_nodeToSave, nullptr))
        {
            saveNode(savedNode);
        }
        if (SceneGraphNode* loadedNode = std::exchange(_nodeToLoad, nullptr))
        {
            loadNode(loadedNode);
        }
        if (std::exchange(_removeSelection, false))
        {
            removeSelectedNodes();
        }
        if (!std::exchange(_renaming._drawn, false))
        {
            finishRenaming();
        }

        if (!lockExplorer && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered())
        {
            if (projectManager->resetSelection(0, false))
            {
                Attorney::EditorSolutionExplorerWindow::setSelectedCamera(_parent, nullptr);
            }
        }

        ImGui::EndChild();
        if (lockExplorer)
        {
            ImGui::EndDisabled();
        }
    }

    void SolutionExplorerWindow::drawDiagnostics()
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
            Util::StringFormatTo(overlay, LOCALE_TEXT("EDITOR_SE_FRAME_TIME_OVERLAY"), _frameTimeAverage, _frameTimeAverage > 0.01f ? 1000.0f / _frameTimeAverage : 0.0f);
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

        if (ImGui::CollapsingHeader(ImGui::LocalisedIconLabel(ICON_FK_TACHOMETER, LOCALE_TEXT("EDITOR_SE_PERF_STATS"), "Performance Stats").c_str()))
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
                U64         localeKey;
            };
            static constexpr StageColumn columns[] = {
                { RenderStage::DISPLAY,      _ID( "EDITOR_SE_STAGE_DISPLAY" ) },
                { RenderStage::SHADOW,       _ID( "EDITOR_SE_STAGE_SHADOWS" ) },
                { RenderStage::REFLECTION,   _ID( "EDITOR_SE_STAGE_REFLECTIONS" ) },
                { RenderStage::REFRACTION,   _ID( "EDITOR_SE_STAGE_REFRACTIONS" ) },
                { RenderStage::NODE_PREVIEW, _ID( "EDITOR_SE_STAGE_PREVIEW" ) }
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
            const char* dataHeader = LOCALE_TEXT("EDITOR_SE_PERF_DATA");
            F32 columnWidth = ImGui::CalcTextSize(dataHeader).x;
            for (const auto& column : columns)
            {
                columnWidth = std::max(columnWidth, ImGui::CalcTextSize(Locale::Get(column.localeKey, false)).x);
            }
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 gridWidth = (columnWidth + style.ItemSpacing.x * 2.f) * to_F32(std::size(columns) + 1u);
            ImGui::SetNextWindowContentSize(ImVec2(gridWidth > ImGui::GetContentRegionAvail().x ? gridWidth : 0.f, 0.f));
            ImGui::BeginChild("StageStatistics", ImVec2(0.f, ImGui::GetTextLineHeightWithSpacing() * 4.f + style.ScrollbarSize + style.WindowPadding.y * 2.f),
                              false, ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::Columns( to_I32( std::size( columns ) + 1u ), "draw_call_columns" );
            ImGui::Separator();

            ImGui::TextUnformatted( dataHeader );
            ImGui::NextColumn();
            for ( const auto& column : columns )
            {
                ImGui::TextUnformatted( Locale::Get( column.localeKey, false ) );
                ImGui::NextColumn();
            }
            ImGui::Separator();

            static bool maxCalls = false;
            if (maxCalls)
            {
                ImGui::TextUnformatted(ImGui::LocalisedIconLabel(ICON_FK_PENCIL, LOCALE_TEXT("EDITOR_SE_PERF_MAX_TAG")).c_str());
            }
            else
            {
                ImGui::TextUnformatted(ICON_FK_PENCIL);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_SE_PERF_DRAW_CMDS_TIP" ) );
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
                    ImGui::SetTooltip( maxCalls ? LOCALE_TEXT( "EDITOR_SE_PERF_CURRENT_CALLS" ) : LOCALE_TEXT( "EDITOR_SE_PERF_MAX_CALLS" ), maxCalls ? current : peak );
                }
                ImGui::NextColumn();
            }

            ImGui::TextUnformatted(ICON_FK_EYE);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_SE_PERF_BIN_ENTRIES_TIP" ) );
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
                ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_PERF_HIZ_TIP"));
            }
            ImGui::PopID();
            ImGui::SameLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_HIZ_COUNTS"), cullCount.x, cullCount.y, cullCount.z, cullCount.w);
            
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_GPU_FRAME_TIME"), perfMetrics._gpuTimeInMS);
            ImGui::NewLine();

            static Time::MainThreadTimings::Report mainThread{};
            constexpr U32 mainThreadRefreshFrames = 16u;
            if (_frameTimeIndex % mainThreadRefreshFrames == 0u)
            {
                mainThread = context().kernel().mainThreadTimings().report();
            }
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_MAIN_THREAD"), mainThread._frame._medianMS, mainThread._frame._p99MS);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip(LOCALE_TEXT("EDITOR_SE_PERF_MAIN_THREAD_TIP"), mainThread._frameCount);
            }
            ImGui::Indent();
            for (size_t i = 0u; i < mainThread._phases.size(); ++i)
            {
                ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_PHASE_TIMING"), Time::Names::mainThreadPhase[i], mainThread._phases[i]._medianMS, mainThread._phases[i]._p99MS);
            }
            ImGui::Unindent();
            if (mainThread._inputAgeCount > 0u)
            {
                ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_INPUT_AGE"), mainThread._inputAge._medianMS, mainThread._inputAge._p99MS);
            }
            else
            {
                ImGui::TextUnformatted(LOCALE_TEXT("EDITOR_SE_PERF_INPUT_AGE_NA"));
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_PERF_INPUT_AGE_TIP"));
            }
            bool lowLatency = context().gfx().framesInFlight() <= Config::LOW_LATENCY_FRAMES_IN_FLIGHT;
            if ( ImGui::Checkbox( LOCALE_TEXT( "EDITOR_SE_PERF_LOW_LATENCY" ), &lowLatency ) )
            {
                context().gfx().framesInFlight( lowLatency ? Config::LOW_LATENCY_FRAMES_IN_FLIGHT : Config::MAX_FRAMES_IN_FLIGHT );
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_SE_PERF_LOW_LATENCY_TIP" ) );
            }
            ImGui::NewLine();
            bool pipelineStats = context().gfx().queryPipelineStatistics();
            if (!pipelineStats)
            {
                _panelEnabledPipelineStats = false;
            }
            const bool externallyEnabledPipelineStats = pipelineStats && !_panelEnabledPipelineStats;
            ImGui::BeginDisabled(externallyEnabledPipelineStats);
            if (ImGui::Checkbox(LOCALE_TEXT("EDITOR_SE_PERF_PIPELINE_STATS"), &pipelineStats))
            {
                _panelEnabledPipelineStats = pipelineStats;
                context().gfx().queryPipelineStatistics(pipelineStats);
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            {
                ImGui::SetTooltip("%s", externallyEnabledPipelineStats
                    ? LOCALE_TEXT("EDITOR_SE_PERF_PIPELINE_STATS_EXT_TIP")
                    : LOCALE_TEXT("EDITOR_SE_PERF_PIPELINE_STATS_TIP"));
            }
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_VERTICES"), Util::commaprint(perfMetrics._verticesSubmitted));
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_PRIMITIVES"), Util::commaprint(perfMetrics._primitivesGenerated));
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_TESS_PATCHES"), Util::commaprint(perfMetrics._tessellationPatches));
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_TESS_INVOCATIONS"), Util::commaprint(perfMetrics._tessellationInvocations));
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_RENDER_TARGETS"), perfMetrics._generatedRenderTargetCount);
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_QUEUED_FRAMES"), perfMetrics._queuedGPUFrames);
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_UNIFORM_ARENA"), (perfMetrics._uniformBufferVRAMUsage / 1024.f));
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_VRAM_USAGE"), (perfMetrics._bufferVRAMUsage.load( std::memory_order_relaxed ) / 1024.f / 1024.f));
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_BUFFERS_IN_FLIGHT"), perfMetrics._gpuBufferCount.load( std::memory_order_relaxed ));
            ImGui::NewLine();
            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_SYNC_IN_FLIGHT"), cachedSyncCount[0], cachedSyncCount[1], cachedSyncCount[2], _maxLocksInFlight);

            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_PERF_SYNC_TIP"));
            }

            ImGui::Text(LOCALE_TEXT("EDITOR_SE_PERF_BUFFER_WRITES"), cachedCamWrites[0], cachedCamWrites[1]);

            ImGui::NewLine();
            ImGui::Separator();
            ImGui::NewLine();
        }
        else
        {
            releasePerformanceQueries();
        }

        if (ImGui::CollapsingHeader(ImGui::LocalisedLabel(LOCALE_TEXT("EDITOR_SE_PHYSICS"), "Physics").c_str(), ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            // Session-only: deliberately does not touch Configuration::Runtime::simSpeed.
            F32 simSpeed = context().pfx().simulationSpeed();
            ImGui::TextUnformatted(LOCALE_TEXT("EDITOR_SE_SIM_SPEED"));
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 resetWidth = ImGui::CalcTextSize("1x").x + style.FramePadding.x * 2.f;
            const F32 speedWidth = std::max(1.f, ImGui::GetContentRegionAvail().x - resetWidth - style.ItemSpacing.x);
            const bool showSteps = speedWidth >= ImGui::GetFrameHeight() * 2.f + ImGui::CalcTextSize("0.00").x + style.ItemInnerSpacing.x * 2.f;
            ImGui::SetNextItemWidth(speedWidth);
            const bool entered = Util::InputFloat("##SimulationSpeed", &simSpeed, showSteps ? 0.1f : 0.f, showSteps ? 1.0f : 0.f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue);
            const bool committed = entered || ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_SIM_SPEED_TIP"));
            }
            if (committed)
            {
                context().pfx().updateTimeStep(simSpeed);
            }
            ImGui::SameLine();
            if (ImGui::Button("1x"))
            {
                context().pfx().updateTimeStep(1.f);
            }
        }
        ImGui::EndChild();
    }

    void SolutionExplorerWindow::drawDayNight(Scene* activeScene)
    {
        if (!ImGui::BeginChild("DayNightContent", ImVec2(0.f, 0.f)))
        {
            ImGui::EndChild();
            return;
        }

        const ImGuiStyle& style = ImGui::GetStyle();
        const char* longitudeLabel = LOCALE_TEXT("EDITOR_SE_LONGITUDE");
        const char* timeFactorLabel = LOCALE_TEXT("EDITOR_SE_TIME_FACTOR");
        const F32 labelWidth = std::max(ImGui::CalcTextSize(longitudeLabel).x, ImGui::CalcTextSize(timeFactorLabel).x);
        ImGui::PushItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - labelWidth - style.ItemInnerSpacing.x));
        bool dayNightEnabled = activeScene->dayNightCycleEnabled();
        const char* enableDayNightText = LOCALE_TEXT("EDITOR_SE_ENABLE_DAY_NIGHT");
        const Str<256> cycleLabel = ImGui::GetContentRegionAvail().x >= ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(enableDayNightText).x
                                  ? ImGui::LocalisedLabel(enableDayNightText, "DayNightCycle")
                                  : ImGui::LocalisedLabel(LOCALE_TEXT("EDITOR_SE_DAY_NIGHT_SHORT"), "DayNightCycle");
        if (ImGui::Checkbox(cycleLabel.c_str(), &dayNightEnabled))
        {
            activeScene->dayNightCycleEnabled(dayNightEnabled);
            Attorney::EditorGeneralWidget::registerUnsavedSceneChanges(_context.editor());
        }

        ImGui::TextUnformatted(ImGui::LocalisedIconLabel(ICON_FK_CLOCK_O, LOCALE_TEXT("EDITOR_SE_TIME_OF_DAY")).c_str());
        SimpleTime time = activeScene->getTimeOfDay();
        SimpleLocation location = activeScene->getGeographicLocation();

        constexpr U8 min = 0u;
        constexpr U8 maxHour = 23u;
        constexpr U8 maxMinute = 59u;

        const bool hourChanged = Util::SliderScalar(LOCALE_TEXT("EDITOR_SE_HOUR"), ImGuiDataType_U8, &time._hour, &min, &maxHour, "%02d");
        const bool minutesChanged = Util::SliderScalar(LOCALE_TEXT("EDITOR_SE_MINUTE"), ImGuiDataType_U8, &time._minutes, &min, &maxMinute, "%02d");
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
        const bool dayChanged = Util::SliderScalar(LOCALE_TEXT("EDITOR_SE_DAY"), ImGuiDataType_U8, &date._day, &minDate, &maxDay, "%02d");
        const bool monthChanged = Util::SliderScalar(LOCALE_TEXT("EDITOR_SE_MONTH"), ImGuiDataType_U8, &date._month, &minDate, &maxMonth, "%02d");
        if (dayChanged || monthChanged)
        {
            activeScene->setSunDate(date);
            Attorney::EditorGeneralWidget::OnSceneDefaultEdited( _context.editor(),
                                                                 dayChanged ? SceneDefaultsField::SUN_DAY
                                                                            : SceneDefaultsField::SUN_MONTH );
        }
        F32 timeFactor = activeScene->getDayNightCycleTimeFactor();
        if (Util::InputFloat(timeFactorLabel, &timeFactor))
        {
            activeScene->setDayNightCycleTimeFactor(CLAMPED(timeFactor, -500.f, 500.f));
            Attorney::EditorGeneralWidget::OnSceneDefaultEdited( _context.editor(),
                                                                 SceneDefaultsField::DAY_NIGHT_SPEED_FACTOR );
        }

        ImGui::TextUnformatted(ImGui::LocalisedIconLabel(ICON_FK_GLOBE_W, LOCALE_TEXT("EDITOR_SE_GLOBAL_POS")).c_str());
        const bool latitudeChanged = Util::SliderFloat(LOCALE_TEXT("EDITOR_SE_LATITUDE"), &location._latitude, -90.f, 90.f, "%.6f");
        const bool longitudeChanged = Util::SliderFloat(longitudeLabel, &location._longitude, -180.f, 180.f, "%.6f");
        if (latitudeChanged || longitudeChanged)
        {
            activeScene->setGeographicLocation(location);
            Attorney::EditorGeneralWidget::registerUnsavedSceneChanges(_context.editor());
        }

        if ( ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_SE_DAY_NIGHT_DETAILS" ), "Day/Night details" ).c_str(), ImGuiTreeNodeFlags_SpanAvailWidth ) )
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
                ImGui::TextWrapped(LOCALE_TEXT("EDITOR_SE_SUN_TIMES"),
                                   ICON_FK_CLOCK_O,
                                   sun.sunsetTime._hour, sun.sunsetTime._minutes,
                                   sun.sunriseTime._hour, sun.sunriseTime._minutes,
                                   sun.noonTime._hour, sun.noonTime._minutes);
            }
            {
                ImGui::TextWrapped(LOCALE_TEXT("EDITOR_SE_SUN_POS_DIR"), ICON_FK_SUN_O, sunPosition.x, sunPosition.y, sunPosition.z, sunDirection.x, sunDirection.y, sunDirection.z);
            }
            {
                ImGui::TextWrapped(LOCALE_TEXT("EDITOR_SE_SUN_ALTITUDE"), ICON_FK_SUN_O, sunAltitude.value, sun.altitudeMax.value);
            }
            {
                ImGui::TextWrapped(LOCALE_TEXT("EDITOR_SE_SUN_AZIMUTH"), ICON_FK_SUN_O, sunAzimuth.value, sun.declination.value);
            }
            {
                ImGui::TextWrapped(LOCALE_TEXT("EDITOR_SE_SUN_TIME_PERIOD"),
                                   ICON_FK_MOON_O,
                                   isNight ? LOCALE_TEXT("EDITOR_SE_PERIOD_NIGHT")
                                           : isDawn ? LOCALE_TEXT("EDITOR_SE_PERIOD_DAWN")
                                                    : isDusk ? LOCALE_TEXT("EDITOR_SE_PERIOD_DUSK")
                                                             : LOCALE_TEXT("EDITOR_SE_PERIOD_DAY"));
            }
        }
        ImGui::PopItemWidth();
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
        const char* limitFPSText = LOCALE_TEXT("EDITOR_SE_LIMIT_FPS");
        const char* fpsShortText = LOCALE_TEXT("EDITOR_SE_FPS_SHORT");
        const Str<256> checkboxLabel = labelBudget >= ImGui::CalcTextSize(limitFPSText).x ? ImGui::LocalisedLabel(limitFPSText, "LimitFPS")
                                     : labelBudget >= ImGui::CalcTextSize(fpsShortText).x ? ImGui::LocalisedLabel(fpsShortText, "LimitFPS")
                                     : Str<256>{ "###LimitFPS" };
        if (ImGui::Checkbox(checkboxLabel.c_str(), &limitEnabled))
        {
            configChanged = _frameRateLimitState.setEnabled(limitEnabled, configuredLimit);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_LIMIT_FPS_TIP"));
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
            ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_FPS_LIMIT_RANGE_TIP"));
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
            ImGui::SetTooltip("%s", LOCALE_TEXT("EDITOR_SE_FPS_LIMIT_INPUT_TIP"));
        }
        ImGui::EndDisabled();
        if (configChanged)
        {
            context().config().changed(true);
        }
    }

    std::span<const I64> SolutionExplorerWindow::selectedNodes() const
    {
        const Selections& selections = context().kernel().projectManager()->activeProject()->getActiveScene()->getCurrentSelection();
        return { selections._selections.data(), selections._selectionCount };
    }

    void SolutionExplorerWindow::drawSelectionActions( const bool inHierarchy )
    {
        struct Action
        {
            const char* _icon;
            const char* _id;
            const char* _shortcut;
            const char* _text;
            const char* _countText; ///< Null if it's for one node
        };
        const auto drawAction = [inHierarchy]( const Action& action, const NodeCreator::NodeSet& nodes ) -> bool
        {
            const size_t count = nodes._nodeGUIDs.size();
            const string text  = count > 1u && action._countText != nullptr ? Util::StringFormat( action._countText, count )
                                                                            : string{ action._text };
            const Str<256> label = inHierarchy ? ImGui::LocalisedIconLabel( action._icon, text.c_str(), action._id )
                                               : ImGui::LocalisedLabel( text.c_str(), action._id );
            const bool clicked = ImGui::MenuItem( label.c_str(), action._shortcut, false, count > 0u && nodes._blockedReason == nullptr );
            if ( nodes._blockedReason != nullptr && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "%s", nodes._blockedReason );
            }
            return clicked;
        };

        const NodeCreator& nodeCreator = Attorney::EditorGeneralWidget::nodeCreator( _parent );
        const Action rename
        {
            ._icon      = ICON_FK_PENCIL,
            ._id        = "Rename",
            ._shortcut  = "F2",
            ._text      = LOCALE_TEXT( "EDITOR_SE_RENAME" ),
            ._countText = nullptr
        };
        if ( drawAction( rename, nodeCreator.checkRenaming( selectedNodes() ) ) )
        {
            renameSelectedNode();
        }
        const Action duplicate
        {
            ._icon      = ICON_FK_FILES_O,
            ._id        = "Duplicate",
            ._shortcut  = "Ctrl+D",
            ._text      = LOCALE_TEXT( "EDITOR_SE_DUPLICATE" ),
            ._countText = LOCALE_TEXT( "EDITOR_SE_DUPLICATE_COUNT" )
        };
        if ( drawAction( duplicate, nodeCreator.checkDuplication( selectedNodes() ) ) )
        {
            duplicateSelectedNodes();
        }
        const Action remove
        {
            ._icon      = ICON_FK_TRASH,
            ._id        = "Remove",
            ._shortcut  = "Del",
            ._text      = LOCALE_TEXT( "EDITOR_SE_REMOVE" ),
            ._countText = LOCALE_TEXT( "EDITOR_SE_REMOVE_COUNT" )
        };
        if ( drawAction( remove, nodeCreator.checkRemoval( selectedNodes() ) ) )
        {
            if ( inHierarchy )
            {
                _removeSelection = true;
            }
            else
            {
                removeSelectedNodes();
            }
        }
    }

    bool SolutionExplorerWindow::duplicateSelectedNodes()
    {
        NodeCreator& nodeCreator = Attorney::EditorGeneralWidget::nodeCreator( _parent );
        const NodeCreator::NodeSet nodes = nodeCreator.checkDuplication( selectedNodes() );
        return applyToNodes( nodes, [&nodeCreator, &nodes]()
        {
            nodeCreator.duplicate( nodes );
        } );
    }

    bool SolutionExplorerWindow::removeSelectedNodes()
    {
        NodeCreator& nodeCreator = Attorney::EditorGeneralWidget::nodeCreator( _parent );
        NodeCreator::NodeSet removal = nodeCreator.checkRemoval( selectedNodes() );
        _removalToConfirm = {};
        return applyToNodes( removal, [this, &nodeCreator, &removal]()
        {
            for ( const I64 guid : removal._nodeGUIDs )
            {
                for ( const SceneGraphNode* lostNode : NodeCreator::FindLostNodes( *resolveNode( guid ) ) )
                {
                    if ( removal._lostGUIDs.empty() )
                    {
                        _lostNodeName = lostNode->name();
                    }
                    removal._lostGUIDs.push_back( lostNode->getGUID() );
                }
            }
            if ( !removal._lostGUIDs.empty() )
            {
                _removalToConfirm = removal;
                _descriptor.focusOnFirstDraw = true; // This window draws the dialog
                return;
            }
            nodeCreator.remove( removal );
        } );
    }

    bool SolutionExplorerWindow::renameSelectedNode()
    {
        const NodeCreator::NodeSet nodes = Attorney::EditorGeneralWidget::nodeCreator( _parent ).checkRenaming( selectedNodes() );
        return applyToNodes( nodes, [this, &nodes]()
        {
            const SceneGraphNode* node = resolveNode( nodes._nodeGUIDs.front() );
            if ( node == nullptr )
            {
                return;
            }
            if ( !_filter.PassFilter( node->name().c_str() ) )
            {
                _filter.Clear();
            }
            s_onlyVisibleNodes = s_onlyVisibleNodes && Attorney::EditorSolutionExplorerWindow::isNodeInView( _parent, *node );
            _renaming = { ._newName = node->name().c_str(), ._nodeGUID = node->getGUID(), ._drawn = true };
            _descriptor.focusOnFirstDraw = true;
        } );
    }

    bool SolutionExplorerWindow::applyToNodes( const NodeCreator::NodeSet& nodes, const DELEGATE<void>& action ) const
    {
        if ( nodes._nodeGUIDs.empty() )
        {
            return false;
        }

        if ( nodes._blockedReason != nullptr )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _parent, nodes._blockedReason, Time::SecondsToMilliseconds<F32>( 3 ), true );
        }
        else
        {
            action();
        }
        return true;
    }

    void SolutionExplorerWindow::drawRenameField( const char* currentName )
    {
        ImGui::SameLine( 0.f, 0.f );
        ImGui::SetNextItemWidth( std::max( ImGui::GetContentRegionAvail().x, 8.f * ImGui::GetFontSize() ) );
        ImGui::PushStyleVarY( ImGuiStyleVar_FramePadding, 0.f );
        if ( !std::exchange( _renaming._started, true ) )
        {
            ImGui::SetKeyboardFocusHere();
        }
        Util::InputTextWithHint( "##Rename", currentName, _renaming._newName, ImGuiInputTextFlags_AutoSelectAll );
        ImGui::PopStyleVar();
        // Opening or closing the node changes the ID of the field, which then doesn't count as deactivated
        const bool wasFocused = std::exchange( _renaming._focused, ImGui::IsItemActive() );
        _renaming._drawn = _renaming._focused || !wasFocused;
    }

    void SolutionExplorerWindow::finishRenaming()
    {
        Renaming renaming = std::exchange( _renaming, {} );
        const SceneGraphNode* node = resolveNode( renaming._nodeGUID );
        // Escape puts the old name back
        if ( node == nullptr || renaming._newName == node->name().c_str() )
        {
            return;
        }
        const std::string& name = Util::Trim( renaming._newName );
        if ( !name.empty() )
        {
            Attorney::EditorGeneralWidget::nodeCreator( _parent ).rename( renaming._nodeGUID, name );
        }
    }

    void SolutionExplorerWindow::drawRemoveNodeDialog()
    {
        const size_t removeCount = _removalToConfirm._nodeGUIDs.size();
        if ( removeCount == 0u )
        {
            return;
        }

        const Str<256> popupTitle = ImGui::LocalisedLabel(LOCALE_TEXT("EDITOR_SE_POPUP_CONFIRM_REMOVE"), "Confirm Remove");
        Util::OpenCenteredPopup(popupTitle.c_str());

        if (ImGui::BeginPopupModal(popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            const SceneGraphNode* node = resolveNode( _removalToConfirm._nodeGUIDs.front() );
            const string removedName   = removeCount > 1u     ? Util::StringFormat( LOCALE_TEXT( "EDITOR_SE_NODE_COUNT" ), removeCount )
                                         : node != nullptr ? string{ node->name().c_str() }
                                                           : string{};
            ImGui::Text( LOCALE_TEXT( "EDITOR_SE_REMOVE_PROMPT" ), removedName.c_str(), _lostNodeName.c_str() );
            ImGui::Separator();

            if (Util::CancelButton(LOCALE_TEXT("EDITOR_COMMON_CANCEL"), ImVec2(120, 0)))
            {
                ImGui::CloseCurrentPopup();
                _removalToConfirm = {};
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            const bool simulationPlaying = _parent.simulationState() == SimulationState::PLAYING;
            ImGui::BeginDisabled( simulationPlaying );
            const bool confirmed = Util::DangerButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) );
            ImGui::EndDisabled();
            if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_SE_TIP_REMOVE_SIM_PLAYING" ) );
            }
            if ( confirmed )
            {
                ImGui::CloseCurrentPopup();
                Attorney::EditorGeneralWidget::nodeCreator( _parent ).remove( _removalToConfirm );
                _removalToConfirm = {};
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

        const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_SE_POPUP_CONFIRM_REPARENT" ), "Confirm Re-parent" );
        SceneGraphNode* childNode  = resolveNode( _childNodeGUID );
        SceneGraphNode* tempParent = resolveNode( _tempParentGUID );
        if ( childNode == nullptr || tempParent == nullptr || tempParent->simulationSpawned() ||
             childNode->parent() == nullptr )
        {
            Util::OpenCenteredPopup( popupTitle.c_str() );
            if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            _childNodeGUID            = -1;
            _tempParentGUID           = -1;
            _reparentConfirmRequested = false;
            return;
        }

        Util::OpenCenteredPopup(popupTitle.c_str());

        if (ImGui::BeginPopupModal(popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text( LOCALE_TEXT( "EDITOR_SE_REPARENT_PROMPT" ), childNode->name().c_str() );
            ImGui::Text( LOCALE_TEXT( "EDITOR_SE_REPARENT_DETAIL" ),
                         childNode->parent()->name().c_str(),
                         tempParent->name().c_str() );
            ImGui::Separator();

            if (Util::CancelButton(LOCALE_TEXT("EDITOR_COMMON_CANCEL"), ImVec2(120, 0)))
            {
                ImGui::CloseCurrentPopup();
                _reparentConfirmRequested = false;
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            const bool simulationPlaying = _parent.simulationState() == SimulationState::PLAYING;
            ImGui::BeginDisabled( simulationPlaying );
            const bool confirmed = Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) );
            ImGui::EndDisabled();
            if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_SE_TIP_REPARENT_SIM_PLAYING" ) );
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

    void SolutionExplorerWindow::goToNode(const SceneGraphNode* sgn) const
    {
        Attorney::EditorSolutionExplorerWindow::showNode(_parent, sgn);
    }

    void SolutionExplorerWindow::saveNode(const SceneGraphNode* sgn) const
    {
        Attorney::EditorSolutionExplorerWindow::saveNode(_parent, sgn);
    }

    void SolutionExplorerWindow::loadNode(SceneGraphNode* sgn) const
    {
        Attorney::EditorSolutionExplorerWindow::loadNode(_parent, sgn);
    }

    void SolutionExplorerWindow::drawChangeParentWindow()
    {
        if (_reparentSelectRequested)
        {
            const Str<256> popupTitle = ImGui::LocalisedLabel(LOCALE_TEXT("EDITOR_SE_POPUP_SELECT_PARENT"), "Select New Parent");
            Util::OpenCenteredPopup(popupTitle.c_str());

            if (ImGui::BeginPopupModal(popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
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

                Str<256> promptText;
                Util::StringFormatTo( promptText,
                                      LOCALE_TEXT( "EDITOR_SE_SELECT_PARENT_PROMPT" ),
                                      childNode->getGUID(),
                                      childNode->name().c_str() );
                ImGui::TextUnformatted( promptText.c_str() );

                if (ImGui::BeginChild("SceneGraph", ImVec2(0, 400), true, 0))
                {
                    printSceneGraphNode(projectManager, root, 0, true, true, false);

                    ImGui::EndChild();
                }

                if (Util::CancelButton(LOCALE_TEXT("EDITOR_COMMON_CANCEL"), ImVec2(120, 0)))
                {
                    _childNodeGUID  = -1;
                    _tempParentGUID = -1;

                    ImGui::CloseCurrentPopup();
                    _reparentSelectRequested = false;
                }

                ImGui::SameLine();
                if (Util::ConfirmButton(LOCALE_TEXT("EDITOR_COMMON_DONE"), ImVec2(120, 0)))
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
