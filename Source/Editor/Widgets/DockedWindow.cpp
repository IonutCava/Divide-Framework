// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DockedWindow.h"

#include "Editor/Headers/Editor.h"
#include "Dynamics/Entities/Units/Headers/Character.h"
#include "Dynamics/Entities/Units/Headers/Unit.h"
#include "ECS/Components/Headers/UnitComponent.h"

#include "ECS/Components/Headers/EditorComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include <IconsForkAwesome.h>
#include <IEntity.h>
#include <imgui.h>
#include <imgui_internal.h>

namespace Divide {

    namespace
    {
        /// The first window is the visible tab
        void DockWindows( const ImGuiID node, const std::initializer_list<const char*> windows )
        {
            for ( const char* window : windows )
            {
                ImGui::DockBuilderDockWindow( window, node );
            }
            ImGui::DockBuilderGetNode( node )->SelectedTabId = ImHashStr( "#TAB", 4, ImHashStr( *windows.begin() ) );
        }

        /// A layout that was saved before a window existed gets it as a tab next to neighbour
        void DockNewWindow( const ImGuiID dockspace, const char* window, const char* neighbour, const char* sceneWindow )
        {
            if ( ImGui::FindWindowSettingsByID( ImHashStr( window ) ) != nullptr )
            {
                return;
            }

            const ImGuiWindowSettings* neighbourSettings = ImGui::FindWindowSettingsByID( ImHashStr( neighbour ) );
            const ImGuiWindowSettings* sceneSettings = ImGui::FindWindowSettingsByID( ImHashStr( sceneWindow ) );
            ImGuiDockNode* node = neighbourSettings != nullptr ? ImGui::DockBuilderGetNode( neighbourSettings->DockId ) : nullptr;
            if ( node != nullptr &&
                ( sceneSettings == nullptr || sceneSettings->DockId != node->ID ) &&
                !node->IsSplitNode() &&
                ImGui::DockNodeGetRootNode( node )->ID == dockspace )
            {
                ImGui::DockBuilderDockWindow( window, node->ID );
            }
        }
    }

    DockedWindow::DockedWindow(Editor& parent, Descriptor descriptor) noexcept
        : _parent(parent),
          _descriptor(MOV(descriptor))
    {
    }

    void DockedWindow::backgroundUpdate()
    {
        backgroundUpdateInternal();
    }

    void DockedWindow::FocusOnFirstDraw(bool& pending) noexcept
    {
        if (!pending)
        {
            return;
        }

        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (ImGuiDockNode* node = window->DockNode)
        {
            if (node->TabBar != nullptr)
            {
                ImGuiTabItem* tab = ImGui::TabBarFindTabByID(node->TabBar, window->TabId);
                if (tab == nullptr)
                {
                    return;
                }
                if (node->SelectedTabId != window->TabId)
                {
                    ImGui::TabBarQueueFocus(node->TabBar, tab);
                    return;
                }
            }
            else if (node->Windows.Size > 1 || (node->SelectedTabId != 0u && node->SelectedTabId != window->TabId))
            {
                return;
            }
        }
        else if (window->DockId != 0u)
        {
            return;
        }

        ImGui::SetWindowFocus();
        pending = false;
    }

    void DockedWindow::UpdateLayout( const ImGuiID dockspace, const ImVec2 size, const DefaultLayoutWindows& windows, const bool reset )
    {
        if ( !reset && ( ImGui::DockBuilderGetNode( dockspace ) != nullptr || !ImGui::GetCurrentContext()->SettingsWindows.empty() ) )
        {
            DockNewWindow( dockspace, windows._diagnostics, windows._output, windows._scene );
            DockNewWindow( dockspace, windows._dayNight, windows._solution, windows._scene );
            DockNewWindow( dockspace, windows._material, windows._properties, windows._scene );
            return;
        }

        ImGui::DockBuilderRemoveNode( dockspace );
        ImGui::DockBuilderAddNode( dockspace, ImGuiDockNodeFlags_DockSpace );
        ImGui::DockBuilderSetNodeSize( dockspace, size );
        ImGuiID centre = dockspace;
        ImGuiID bottomLeft = 0u;
        ImGuiID bottomRight = 0u;
        ImGuiID left = 0u;
        ImGuiID right = 0u;
        ImGui::DockBuilderSplitNode( centre, ImGuiDir_Down, 0.135f, &bottomLeft, &centre );
        ImGui::DockBuilderSplitNode( bottomLeft, ImGuiDir_Right, 0.53f, &bottomRight, &bottomLeft );
        ImGui::DockBuilderSplitNode( centre, ImGuiDir_Left, 0.17f, &left, &centre );
        ImGui::DockBuilderSplitNode( centre, ImGuiDir_Right, 0.2f, &right, &centre );
        DockWindows( left, { windows._solution, windows._postFX, windows._dayNight } );
        DockWindows( right, { windows._properties, windows._material } );
        DockWindows( centre, { windows._scene, windows._preview } );
        DockWindows( bottomLeft, { windows._output, windows._diagnostics } );
        DockWindows( bottomRight, { windows._content } );
        ImGui::DockBuilderFinish( dockspace );
    }

    void DockedWindow::draw(const bool readOnly)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        ImGui::SetNextWindowPos(_descriptor.position, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(_descriptor.size, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(_descriptor.minSize, _descriptor.maxSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, _descriptor.minSize);
        ImGui::GetStyle().WindowMenuButtonPosition = _descriptor.showCornerButton ? ImGuiDir_Left : ImGuiDir_None;

        if ( readOnly )
        {
            ImGui::BeginDisabled();
        }

        const bool windowOpen = ImGui::Begin(_descriptor.name.c_str(), nullptr, windowFlags() | _descriptor.flags);
        FocusOnFirstDraw(_descriptor.focusOnFirstDraw);
        if (windowOpen) [[likely]]
        {
            _visible = true;
            _focused = ImGui::IsWindowFocused();
            _hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
            if (enabled()) [[likely]]
            {
                drawInternal();
            }
        } 
        else
        {
            _visible = false;
            _focused = false;
            _hovered = false;
        }
        ImGui::PopStyleVar();
        ImGui::End();

        if (readOnly)
        {
            ImGui::EndDisabled();
        }
    }

    
    const char* DockedWindow::getIconForNode(const SceneGraphNode* sgn) noexcept
    {
        switch (sgn->getNode().type())
        {
            case SceneNodeType::TYPE_WATER: return ICON_FK_SHIP;
            case SceneNodeType::TYPE_PARTICLE_EMITTER: return ICON_FK_FIRE;
            case SceneNodeType::TYPE_SKY: return ICON_FK_CLOUD;
            case SceneNodeType::TYPE_INFINITEPLANE: return ICON_FK_ARROWS;
            case SceneNodeType::TYPE_VEGETATION: return ICON_FK_TREE;
            case SceneNodeType::TYPE_SPHERE_3D: return ICON_FK_CIRCLE;
            case SceneNodeType::TYPE_BOX_3D: return ICON_FK_CUBE;
            case SceneNodeType::TYPE_QUAD_3D: return ICON_FK_SQUARE;
            case SceneNodeType::TYPE_MESH: return ICON_FK_BUILDING;
            case SceneNodeType::TYPE_SUBMESH: return ICON_FK_PUZZLE_PIECE;
            case SceneNodeType::TYPE_TERRAIN: return ICON_FK_TREE;
            case SceneNodeType::TYPE_TRANSFORM:
            {
                if (sgn->HasComponents(ComponentType::DIRECTIONAL_LIGHT))
                {
                    return ICON_FK_SUN;
                }
                else if (sgn->HasComponents(ComponentType::POINT_LIGHT))
                {
                    return ICON_FK_LIGHTBULB_O;
                }
                else if (sgn->HasComponents(ComponentType::SPOT_LIGHT))
                {
                    return ICON_FK_DOT_CIRCLE_O;
                }
                else if (sgn->HasComponents(ComponentType::SCRIPT))
                {
                    return ICON_FK_FILE_TEXT;
                }
                else if (sgn->HasComponents(ComponentType::ENVIRONMENT_PROBE))
                {
                    return ICON_FK_GLOBE;
                }
                else if (sgn->HasComponents(ComponentType::UNIT))
                {
                    const UnitComponent* comp = sgn->GetComponent<UnitComponent>();
                    if (comp->getUnit() != nullptr)
                    {
                        switch(comp->getUnit()->type())
                        {
                            case UnitType::UNIT_TYPE_CHARACTER:
                            {
                                switch (comp->getUnit<Character>()->characterType())
                                {
                                    case Character::CharacterType::CHARACTER_TYPE_NPC: return ICON_FK_FEMALE;
                                    case Character::CharacterType::CHARACTER_TYPE_PLAYER: return ICON_FK_GAMEPAD;
                                    default: break;
                                }
                            } break;
                            case UnitType::UNIT_TYPE_VEHICLE:
                            {
                                return ICON_FK_CAR;
                            }
                            default: break;
                        }
                    }
                }
                return ICON_FK_ARROWS;
            }

            default: break;
        }

        return ICON_FK_QUESTION;
    }
} //namespace Divide
