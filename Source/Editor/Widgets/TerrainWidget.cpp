// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TerrainWidget.h"

#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/TerrainEditor.h"
#include "Editor/Headers/Utils.h"
#include "Platform/File/Headers/FileManagement.h"

#include <IconsForkAwesome.h>
#include <imgui_stdlib.h>

namespace Divide
{
    namespace
    {
        constexpr const char* DIALOG_NAME      = "Add Terrain";
        constexpr const char* NEW_FOLDER_LABEL = "New terrain";
        constexpr const char* DEFAULT_MATERIAL = "std_grass";
        constexpr F32         MIN_TILE_SIZE    = 0.1f; // Metres

        [[nodiscard]] bool DrawText( const char* label, const char* hint, string& text )
        {
            std::string edited{ text.c_str() };
            const bool  changed = ImGui::InputTextWithHint( label, hint, &edited );
            if ( changed )
            {
                text = edited.c_str();
            }
            return changed;
        }

        /// Returns true when the user wants to pick an image
        [[nodiscard]] bool DrawImagePath( const char* hint, string& path )
        {
            const F32 buttonWidth = ImGui::CalcTextSize( "Browse..." ).x + ImGui::GetStyle().FramePadding.x * 2.f;
            ImGui::SetNextItemWidth( -( buttonWidth + ImGui::GetStyle().ItemSpacing.x ) );
            const bool typed = DrawText( "##path", hint, path );
            DIVIDE_UNUSED( typed );
            ImGui::SameLine();
            return ImGui::Button( "Browse..." );
        }

        void DrawSize( U16& side )
        {
            if ( ImGui::BeginCombo( "Size", Util::StringFormat( "{0} x {0} m", side ).c_str() ) )
            {
                for ( U32 option = Config::Terrain::MIN_SIDE; option <= Config::Physics::MAX_TERRAIN_HEIGHTFIELD_SIDE; option *= 2u )
                {
                    if ( ImGui::Selectable( Util::StringFormat( "{0} x {0} m", option ).c_str(), option == side ) )
                    {
                        side = to_U16( option );
                    }
                }
                ImGui::EndCombo();
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "One height sample per metre. Heightmaps of another size are resized to fit" );
            }
        }
    }

    TerrainWidget::TerrainWidget( TerrainEditor& terrainEditor, NodeCreator& nodeCreator ) noexcept
        : _terrainEditor( terrainEditor )
        , _nodeCreator( nodeCreator )
    {
    }

    void TerrainWidget::Form::reset( const TerrainSettings& settings )
    {
        _settings = settings;
        _imagePicker.reset();
    }

    void TerrainWidget::openDialog( const I64 parentGUID )
    {
        _folders         = TerrainFolderNames();
        _materials       = GroundMaterialNames();
        _selectedFolder  = 0u;
        _parentGUID      = parentGUID;
        _dialogRequested = true;

        _newName = UniqueNodeName( GetNodeKindInfo( NodeKind::TERRAIN )._nodeName, []( const std::string_view name )
        {
            return TerrainNameProblem( name ) != nullptr;
        } ).c_str();
        _nameProblem = nullptr;

        _new.reset( {} );
        _new._settings._heightSource = TerrainHeightSource::FLAT;
        TerrainGroundLayer& ground = _new._settings._blendMaps.emplace_back()._layers.front();
        if ( !_materials.empty() )
        {
            const auto grass = std::ranges::find( _materials, DEFAULT_MATERIAL );
            ground._material = grass != _materials.end() ? *grass : _materials.front();
        }
    }

    void TerrainWidget::drawDialog()
    {
        if ( std::exchange( _dialogRequested, false ) )
        {
            ImGui::OpenPopup( DIALOG_NAME );
        }

        const F32 fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize( ImVec2( fontSize * 40.f, fontSize * 42.f ), ImGuiCond_Appearing );
        if ( !ImGui::BeginPopupModal( DIALOG_NAME ) )
        {
            return;
        }

        const bool  isNew   = _selectedFolder == 0u;
        const char* problem = nullptr;
        if ( ImGui::BeginChild( "Settings", ImVec2( 0.f, -2.f * ImGui::GetFrameHeightWithSpacing() ) ) )
        {
            if ( ImGui::BeginCombo( "Files", isNew ? NEW_FOLDER_LABEL : _folders[_selectedFolder - 1u].c_str() ) )
            {
                for ( size_t i = 0u; i <= _folders.size(); ++i )
                {
                    if ( ImGui::Selectable( i == 0u ? NEW_FOLDER_LABEL : _folders[i - 1u].c_str(), i == _selectedFolder ) )
                    {
                        _selectedFolder = i;
                    }
                }
                ImGui::EndCombo();
            }

            if ( isNew )
            {
                if ( DrawText( "Name", "", _newName ) )
                {
                    _nameProblem = TerrainNameProblem( _newName );
                }
                drawSettings( _new, false );
                problem = _nameProblem != nullptr ? _nameProblem : TerrainSettingsProblem( _new._settings );
            }
            else
            {
                ImGui::TextWrapped( "Adds the terrain as it is. Its heights and ground can be changed in the property panel." );
            }
        }
        ImGui::EndChild();

        if ( problem == nullptr )
        {
            problem = _terrainEditor.blockedReason();
        }
        ImGui::TextColored( Util::ThemeColours::Current()._danger, "%s", problem != nullptr ? problem : "" );

        const bool cancelled = Util::CancelButton( "Cancel", ImVec2( fontSize * 8.f, 0.f ) );
        ImGui::SameLine();
        ImGui::BeginDisabled( problem != nullptr );
        const bool confirmed = Util::ConfirmButton( "Add", ImVec2( fontSize * 8.f, 0.f ) );
        ImGui::EndDisabled();

        if ( confirmed )
        {
            if ( isNew )
            {
                _terrainEditor.create( _newName, _new._settings, _parentGUID );
            }
            else
            {
                _nodeCreator.addTerrain( _folders[_selectedFolder - 1u], GetNodeKindInfo( NodeKind::TERRAIN )._nodeName, _parentGUID );
            }
        }
        if ( confirmed || cancelled )
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void TerrainWidget::drawProperties( const string& folder )
    {
        if ( !ImGui::CollapsingHeader( ICON_FK_TREE " Heights and Ground", ImGuiTreeNodeFlags_DefaultOpen ) )
        {
            return;
        }

        if ( folder != _editedFolder || _changeCount != _terrainEditor.changeCount() )
        {
            _editedFolder = folder;
            _changeCount  = _terrainEditor.changeCount();
            _materials    = GroundMaterialNames();
            _saved        = {};
            _editable     = LoadTerrainSettings( Paths::g_heightmapLocation / folder, _saved );
            _edited.reset( _saved );
        }
        if ( !_editable )
        {
            ImGui::TextWrapped( "Only square terrains can be changed here, and only if the files in Assets/Terrain/%s can be read.", folder.c_str() );
            return;
        }

        ImGui::PushID( "Terrain" );
        const char* blockedReason = _terrainEditor.blockedReason();
        ImGui::BeginDisabled( blockedReason != nullptr );
        drawSettings( _edited, true );

        ImGui::Spacing();
        const bool  changed = _edited._settings != _saved;
        const char* problem = TerrainSettingsProblem( _edited._settings );
        ImGui::BeginDisabled( !changed );
        const bool reverted = Util::CancelButton( "Revert" );
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled( !changed || problem != nullptr );
        const bool applied = Util::ConfirmButton( "Apply" );
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled( "%s", blockedReason != nullptr ? blockedReason : changed && problem != nullptr ? problem : "" );
        ImGui::TextWrapped( "Apply changes the files in Assets/Terrain/%s at once, for every scene that uses them.", folder.c_str() );
        ImGui::PopID();

        if ( applied )
        {
            _terrainEditor.apply( folder, _edited._settings );
        }
        else if ( reverted )
        {
            _edited.reset( _saved );
        }
    }

    void TerrainWidget::drawSettings( Form& form, const bool hasHeights ) const
    {
        TerrainSettings& settings = form._settings;
        bool             pick     = false;

        ImGui::SeparatorText( "Heights" );
        I32 source = to_base( settings._heightSource );
        if ( hasHeights )
        {
            ImGui::RadioButton( "Keep", &source, to_base( TerrainHeightSource::CURRENT ) );
            ImGui::SameLine();
        }
        ImGui::RadioButton( "Flat", &source, to_base( TerrainHeightSource::FLAT ) );
        ImGui::SameLine();
        ImGui::RadioButton( "From a heightmap", &source, to_base( TerrainHeightSource::FILE ) );
        settings._heightSource = static_cast<TerrainHeightSource>( source );
        if ( settings._heightSource == TerrainHeightSource::FILE && DrawImagePath( "16-bit PNG or RAW", settings._heightFile ) )
        {
            pick            = true;
            form._pickedFor = 0u;
        }
        DrawSize( settings._side );
        ImGui::InputFloat( "Lowest altitude (m)", &settings._altitudeRange.x, 0.f, 0.f, "%.2f" );
        ImGui::InputFloat( "Highest altitude (m)", &settings._altitudeRange.y, 0.f, 0.f, "%.2f" );

        size_t removed = settings._blendMaps.size();
        for ( size_t i = 0u; i < settings._blendMaps.size(); ++i )
        {
            TerrainBlendMap& blendMap = settings._blendMaps[i];
            ImGui::PushID( to_I32( i ) );
            ImGui::SeparatorText( Util::StringFormat( "Blend map {}", i + 1u ).c_str() );
            if ( DrawImagePath( blendMap._file.empty() ? "No image: the red channel everywhere" : blendMap._file.c_str(), blendMap._source ) )
            {
                pick            = true;
                form._pickedFor = i + 1u;
            }
            drawLayers( blendMap );
            if ( settings._blendMaps.size() > 1u && ImGui::Button( ICON_FK_TRASH " Remove blend map" ) )
            {
                removed = i;
            }
            ImGui::PopID();
        }
        if ( removed < settings._blendMaps.size() )
        {
            settings._blendMaps.erase( settings._blendMaps.begin() + removed );
            form._imagePicker.reset();
        }

        ImGui::Spacing();
        ImGui::BeginDisabled( settings._blendMaps.size() >= Config::Terrain::MAX_BLEND_MAPS );
        if ( ImGui::Button( ICON_FK_PLUS " Add blend map" ) )
        {
            settings._blendMaps.emplace_back();
        }
        ImGui::EndDisabled();

        if ( pick )
        {
            form._imagePicker.emplace( false, true );
        }
        if ( !form._imagePicker.has_value() )
        {
            return;
        }

        const bool   forHeights  = form._pickedFor == 0u;
        const string startFolder = form._pickFolder.empty() ? Paths::g_heightmapLocation.string() : form._pickFolder;
        const ImVec2 centre      = ImGui::GetMainViewport()->GetCenter();
        const ImVec2 size( ImGui::GetFontSize() * 45.f, ImGui::GetFontSize() * 35.f );
        const char* picked = form._imagePicker->chooseFileDialog( pick,                                                            //dialogTriggerButton
                                                                  startFolder.c_str(),                                             //directory
                                                                  forHeights ? ".png;.raw;.r16" : ".png;.tga;.jpg",                //fileFilterExtensionString
                                                                  forHeights ? "Choose a heightmap" : "Choose a blend map",        //windowTitle
                                                                  size,                                                            //windowSize
                                                                  ImVec2( centre.x - size.x * 0.5f, centre.y - size.y * 0.5f ) ); //windowPos
        if ( picked[0] != '\0' )
        {
            ( forHeights ? settings._heightFile : settings._blendMaps[form._pickedFor - 1u]._source ) = picked;
            form._pickFolder = splitPathToNameAndLocation( ResourcePath{ picked } )._path.string();
        }
        if ( picked[0] != '\0' || form._imagePicker->hasUserJustCancelledDialog() )
        {
            form._imagePicker.reset();
        }
    }

    void TerrainWidget::drawLayers( TerrainBlendMap& blendMap ) const
    {
        constexpr std::array<const char*, 4> channelLabels = { "Red", "Green", "Blue", "Alpha" };

        if ( !ImGui::BeginTable( "Layers", 3, ImGuiTableFlags_SizingStretchProp ) )
        {
            return;
        }
        ImGui::TableSetupColumn( "Channel", ImGuiTableColumnFlags_WidthFixed );
        ImGui::TableSetupColumn( "Ground material", ImGuiTableColumnFlags_WidthStretch, 2.f );
        ImGui::TableSetupColumn( "Tile size (m)", ImGuiTableColumnFlags_WidthStretch, 1.f );
        ImGui::TableHeadersRow();

        for ( size_t channel = 0u; channel < channelLabels.size(); ++channel )
        {
            TerrainGroundLayer& layer = blendMap._layers[channel];
            ImGui::PushID( to_I32( channel ) );

            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( channelLabels[channel] );

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth( -FLT_MIN );
            if ( ImGui::BeginCombo( "##material", layer._material.empty() ? "None" : layer._material.c_str() ) )
            {
                if ( ImGui::Selectable( "None", layer._material.empty() ) )
                {
                    layer._material.clear();
                }
                for ( const string& material : _materials )
                {
                    if ( ImGui::Selectable( material.c_str(), material == layer._material ) )
                    {
                        layer._material = material;
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth( -FLT_MIN );
            ImGui::BeginDisabled( layer._material.empty() );
            F32 tileSize = layer._tileSize.s;
            if ( ImGui::InputFloat( "##tileSize", &tileSize, 0.f, 0.f, "%.2f" ) )
            {
                layer._tileSize.set( std::max( tileSize, MIN_TILE_SIZE ) );
            }
            ImGui::EndDisabled();

            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}
