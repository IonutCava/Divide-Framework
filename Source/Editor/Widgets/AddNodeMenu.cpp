// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/AddNodeMenu.h"
#include "Headers/TerrainWidget.h"

#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/Utils.h"
#include "Geometry/Importer/Headers/MeshImporter.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/File/Headers/FileManagement.h"

#include <IconsForkAwesome.h>
#include <imgui_internal.h>

namespace Divide
{
    namespace
    {
        constexpr const char* MODEL_PICKER_NAME = "Add 3D Model";

        [[nodiscard]] bool IsModelFile( const ResourcePath& path )
        {
            return std::ranges::any_of( g_geometryExtensions, [&path]( const char* extension ) { return hasExtension( path, extension ); } );
        }

        /// The sub-menu of parent that leads to group, or COUNT if group is elsewhere
        [[nodiscard]] NodeKindGroup SubMenuTowards( const NodeKindGroup parent, NodeKindGroup group ) noexcept
        {
            while ( group != NodeKindGroup::TOP )
            {
                const NodeKindGroup next = GetNodeKindGroupInfo( group )._parent;
                if ( next == parent )
                {
                    return group;
                }
                group = next;
            }
            return NodeKindGroup::COUNT;
        }
    }

    AddNodeMenu::AddNodeMenu( NodeCreator& creator, TerrainWidget& terrainWidget ) noexcept
        : _creator( creator )
        , _terrainWidget( terrainWidget )
    {
    }

    void AddNodeMenu::drawEntries( const SceneGraphNode* parent )
    {
        const SceneGraphNode* selected = parent == nullptr ? _creator.selectedNode() : nullptr;
        if ( parent == nullptr )
        {
            parent = _creator.targetParent();
        }
        if ( parent == nullptr )
        {
            ImGui::TextDisabled( "No scene is open" );
            return;
        }

        if ( selected != nullptr )
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled( "Add to" );
            ImGui::SameLine();
            if ( ImGui::RadioButton( Util::StringFormat( "{}###SelectedNode", selected->name() ).c_str(), !_creator.addToRoot() ) )
            {
                _creator.addToRoot( false );
            }
            ImGui::SameLine();
            if ( ImGui::RadioButton( "Scene root", _creator.addToRoot() ) )
            {
                _creator.addToRoot( true );
            }
        }
        else
        {
            ImGui::TextDisabled( "Add to %s", parent->parent() != nullptr ? parent->name().c_str() : "the scene root" );
        }

        ImGui::Separator();
        drawGroup( NodeKindGroup::TOP, _creator.addContext( *parent ), parent->getGUID() );
    }

    void AddNodeMenu::drawGroup( const NodeKindGroup group, const NodeAddContext& context, const I64 parentGUID )
    {
        std::array<bool, to_base( NodeKindGroup::COUNT )> drawn{};
        for ( U8 i = 0u; i < to_base( NodeKind::COUNT ); ++i )
        {
            const NodeKind kind = static_cast<NodeKind>( i );
            const NodeKindGroup kindGroup = GetNodeKindInfo( kind )._group;
            if ( kindGroup == group )
            {
                drawEntry( kind, context, parentGUID );
                continue;
            }

            const NodeKindGroup subMenu = SubMenuTowards( group, kindGroup );
            if ( subMenu == NodeKindGroup::COUNT || std::exchange( drawn[to_base( subMenu )], true ) )
            {
                continue;
            }

            const NodeKindGroupInfo& info = GetNodeKindGroupInfo( subMenu );
            if ( ImGui::BeginMenuEx( info._label, info._icon ) )
            {
                drawGroup( subMenu, context, parentGUID );
                ImGui::EndMenu();
            }
        }
    }

    void AddNodeMenu::drawEntry( const NodeKind kind, const NodeAddContext& context, const I64 parentGUID )
    {
        const NodeKindInfo& info = GetNodeKindInfo( kind );
        const char* blockedReason = NodeKindBlockedReason( kind, context );

        if ( ImGui::MenuItemEx( info._label, info._icon, nullptr, false, blockedReason == nullptr ) )
        {
            if ( kind == NodeKind::MODEL )
            {
                openModelPicker( parentGUID );
            }
            else if ( kind == NodeKind::TERRAIN )
            {
                _terrainWidget.openDialog( parentGUID );
            }
            else
            {
                _creator.add( kind, parentGUID );
            }
        }
        if ( blockedReason != nullptr && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
        {
            ImGui::SetTooltip( "%s", blockedReason );
        }
    }

    void AddNodeMenu::openModelPicker( const I64 parentGUID )
    {
        vector<DirectoryEntry> entries;
        const FileError error = listDirectory( Paths::g_modelsLocation, true, entries );
        if ( error != FileError::NONE )
        {
            Console::errorfn( "Couldn't list every model in [ {} ]: {}", Paths::g_modelsLocation.string(), Names::fileError[to_base( error )] );
        }

        _models.clear();
        for ( const DirectoryEntry& entry : entries )
        {
            if ( entry._type == FileSystemEntryType::FILE && IsModelFile( entry._path ) )
            {
                _models.emplace_back( entry._path.fileSystemPath().generic_string() );
            }
        }
        std::ranges::sort( _models );
        _modelFilter.Clear();
        filterModels();

        _modelParentGUID = parentGUID;
        _modelPickerRequested = true;
    }

    void AddNodeMenu::filterModels()
    {
        _selectedModel = 0u;
        _shownModels.clear();
        for ( U32 i = 0u; i < to_U32( _models.size() ); ++i )
        {
            if ( _modelFilter.PassFilter( _models[i].c_str() ) )
            {
                _shownModels.push_back( i );
            }
        }
    }

    void AddNodeMenu::drawModelPicker()
    {
        if ( std::exchange( _modelPickerRequested, false ) )
        {
            ImGui::OpenPopup( MODEL_PICKER_NAME );
        }

        const F32 fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize( ImVec2( fontSize * 45.f, fontSize * 30.f ), ImGuiCond_Appearing );
        if ( !ImGui::BeginPopupModal( MODEL_PICKER_NAME ) )
        {
            return;
        }

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted( ICON_FK_SEARCH );
        ImGui::SameLine();
        if ( ImGui::IsWindowAppearing() )
        {
            ImGui::SetKeyboardFocusHere();
        }
        if ( Util::DrawTextFilter( _modelFilter, "##Search", ImGui::GetContentRegionAvail().x ) )
        {
            filterModels();
        }

        // Owned here, so the arrow keys don't move the focus out of the search field
        const ImGuiID keyOwner = ImGui::GetID( "ModelKeys" );
        ImGui::SetKeyOwner( ImGuiKey_UpArrow, keyOwner );
        ImGui::SetKeyOwner( ImGuiKey_DownArrow, keyOwner );
        const size_t previousModel = _selectedModel;
        if ( ImGui::IsKeyPressed( ImGuiKey_UpArrow, ImGuiInputFlags_Repeat, keyOwner ) && _selectedModel > 0u )
        {
            --_selectedModel;
        }
        if ( ImGui::IsKeyPressed( ImGuiKey_DownArrow, ImGuiInputFlags_Repeat, keyOwner ) && _selectedModel + 1u < _shownModels.size() )
        {
            ++_selectedModel;
        }
        const bool scrollToSelected = _selectedModel != previousModel;

        bool confirmed = false;
        if ( ImGui::BeginChild( "Models", ImVec2( 0.f, -ImGui::GetFrameHeightWithSpacing() ), true, ImGuiWindowFlags_HorizontalScrollbar ) )
        {
            if ( _shownModels.empty() )
            {
                ImGui::TextDisabled( _models.empty() ? "There are no model files in Assets/Models" : "No model matches the search" );
            }

            ImGuiListClipper clipper;
            clipper.Begin( to_I32( _shownModels.size() ) );
            if ( scrollToSelected )
            {
                clipper.IncludeItemByIndex( to_I32( _selectedModel ) );
            }
            while ( clipper.Step() )
            {
                for ( size_t i = to_size( clipper.DisplayStart ); i < to_size( clipper.DisplayEnd ); ++i )
                {
                    if ( ImGui::Selectable( _models[_shownModels[i]].c_str(), i == _selectedModel, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups ) )
                    {
                        _selectedModel = i;
                        confirmed = confirmed || ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left );
                    }
                    if ( scrollToSelected && i == _selectedModel )
                    {
                        ImGui::ScrollToItem( ImGuiScrollFlags_KeepVisibleEdgeY );
                    }
                }
            }
        }
        ImGui::EndChild();

        const bool cancelled = Util::CancelButton( "Cancel", ImVec2( fontSize * 8.f, 0.f ) ) || ImGui::IsKeyPressed( ImGuiKey_Escape );
        ImGui::SameLine();
        ImGui::BeginDisabled( _shownModels.empty() );
        confirmed = Util::ConfirmButton( "Add", ImVec2( fontSize * 8.f, 0.f ) ) || ImGui::IsKeyPressed( ImGuiKey_Enter ) || ImGui::IsKeyPressed( ImGuiKey_KeypadEnter ) || confirmed;
        ImGui::EndDisabled();

        if ( confirmed && !cancelled && _selectedModel < _shownModels.size() )
        {
            _creator.addModel( _models[_shownModels[_selectedModel]], _modelParentGUID );
            ImGui::CloseCurrentPopup();
        }
        else if ( cancelled )
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}
