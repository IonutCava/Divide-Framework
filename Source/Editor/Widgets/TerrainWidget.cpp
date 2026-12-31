// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TerrainWidget.h"

#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/TerrainEditor.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

#include <IconsForkAwesome.h>

namespace Divide
{
    namespace
    {
        constexpr const char* DEFAULT_MATERIAL = "std_grass";
        constexpr F32         MIN_TILE_SIZE    = 0.1f; // Metres

        [[nodiscard]] Str<256> DialogName()
        {
            return ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_TERRAIN_ADD_TITLE" ), "Add Terrain" );
        }

        [[nodiscard]] Str<256> SaveAsName()
        {
            return ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_TERRAIN_SAVE_AS_TITLE" ), "Save As New Terrain" );
        }

        [[nodiscard]] string SizeLabel( const U32 side )
        {
            return Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_SIZE_OPTION" ), side );
        }

        void DrawSize( U16& side )
        {
            DrawFieldLabel( LOCALE_TEXT( "EDITOR_TERRAIN_SIZE" ) );
            if ( Util::BeginCombo( "##Size", SizeLabel( side ).c_str() ) )
            {
                for ( U32 option = Config::Terrain::MIN_SIDE; option <= Config::Physics::MAX_TERRAIN_HEIGHTFIELD_SIDE; option *= 2u )
                {
                    if ( ImGui::Selectable( SizeLabel( option ).c_str(), option == side ) )
                    {
                        side = to_U16( option );
                    }
                }
                ImGui::EndCombo();
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_TERRAIN_SIZE_TIP" ) );
            }
        }
    }

    TerrainWidget::TerrainWidget( PlatformContext& context, TerrainEditor& terrainEditor, NodeCreator& nodeCreator ) noexcept
        : _terrainEditor( terrainEditor )
        , _nodeCreator( nodeCreator )
        , _newMaterial( context )
        , _new{ ._settings = {}, ._images = ImageFields{ context }, ._newMaterialFor = {} }
        , _edited{ ._settings = {}, ._images = ImageFields{ context }, ._newMaterialFor = {} }
    {
    }

    void TerrainWidget::Form::reset( const TerrainSettings& settings )
    {
        _settings = settings;
        _images.forgetDialog();
        _newMaterialFor.reset();
    }

    void TerrainWidget::FolderName::reset( const std::string_view base )
    {
        _text    = UniqueNodeName( UsableFolderName( base ), []( const std::string_view name ) { return TerrainNameProblem( name ) != nullptr; } ).c_str();
        _problem = nullptr;
    }

    void TerrainWidget::FolderName::draw()
    {
        DrawFieldLabel( LOCALE_TEXT( "EDITOR_COMMON_NAME" ) );
        if ( DrawTextField( "##Name", "", _text ) )
        {
            _problem = TerrainNameProblem( _text );
        }
    }

    void TerrainWidget::openDialog( const I64 parentGUID )
    {
        _folders         = TerrainFolderNames();
        _materials       = GroundMaterialNames();
        _selectedFolder  = 0u;
        _parentGUID      = parentGUID;
        _dialogRequested = true;
        _isCreating      = false;

        _newName.reset( GetNodeKindInfo( NodeKind::TERRAIN )._nodeName );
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
        _needsSelection = std::exchange( _panelIsBusy, false ); // The panels are drawn first
        if ( std::exchange( _dialogRequested, false ) )
        {
            ImGui::OpenPopup( DialogName().c_str() );
        }

        const bool      isNew    = _selectedFolder == 0u;
        const bool      wasTall  = std::exchange( _isTall, isNew );
        const F32       fontSize = ImGui::GetFontSize();
        const ImGuiCond sizeCond = isNew && wasTall ? ImGuiCond_Appearing : ImGuiCond_Always;
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize( ImVec2( fontSize * 40.f, isNew ? fontSize * 42.f : 0.f ), sizeCond );
        if ( !ImGui::BeginPopupModal( DialogName().c_str() ) )
        {
            return;
        }

        const char* problem      = nullptr;
        const char* failure      = _terrainEditor.failure( _newName._text, _new._settings );
        const bool  isWriting    = _isCreating && _terrainEditor.creating();
        const bool  created      = std::exchange( _isCreating, isWriting ) && !isWriting && failure == nullptr;
        const F32   footerHeight = ImGui::GetFrameHeightWithSpacing() + 2.f * ImGui::GetTextLineHeightWithSpacing();
        ImGui::BeginDisabled( isWriting );
        if ( ImGui::BeginChild( "Settings", ImVec2( 0.f, isNew ? -footerHeight : 0.f ), isNew ? ImGuiChildFlags_None : ImGuiChildFlags_AutoResizeY ) )
        {
            const Str<256> newFolderLabel = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_TERRAIN_FILES_NEW" ), "New" );
            DrawFieldLabel( LOCALE_TEXT( "EDITOR_TERRAIN_FILES" ) );
            if ( Util::BeginCombo( "##Files", isNew ? LOCALE_TEXT( "EDITOR_TERRAIN_FILES_NEW" ) : _folders[_selectedFolder - 1u].c_str() ) )
            {
                for ( size_t i = 0u; i <= _folders.size(); ++i )
                {
                    if ( ImGui::Selectable( i == 0u ? newFolderLabel.c_str() : _folders[i - 1u].c_str(), i == _selectedFolder ) )
                    {
                        _selectedFolder = i;
                    }
                }
                ImGui::EndCombo();
            }

            if ( isNew )
            {
                _newName.draw();
                drawSettings( _new, false );
                problem = _newName._problem != nullptr ? _newName._problem : TerrainSettingsProblem( _new._settings );
            }
            else
            {
                ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_TERRAIN_FILES_EXISTING_HINT" ) );
            }
        }
        ImGui::EndChild();

        if ( problem == nullptr )
        {
            problem = _terrainEditor.blockedReason();
        }
        const bool cancelled = Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( fontSize * 8.f, 0.f ) ) || ( !isWriting && !_new._images.isDialogOpen() && ImGui::Shortcut( ImGuiKey_Escape ) );
        ImGui::SameLine();
        ImGui::BeginDisabled( problem != nullptr );
        const bool confirmed = Util::ConfirmButton( LOCALE_TEXT( "EDITOR_ADD_NODE_MENU" ), ImVec2( fontSize * 8.f, 0.f ) );
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if ( isWriting )
        {
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_TERRAIN_CREATING_NOW" ) );
        }
        else
        {
            DrawProblem( problem != nullptr || !isNew ? problem : failure );
        }

        if ( confirmed )
        {
            if ( isNew )
            {
                _terrainEditor.create( _newName._text, _new._settings, _parentGUID );
                _isCreating = true;
            }
            else
            {
                _nodeCreator.addTerrain( _folders[_selectedFolder - 1u], GetNodeKindInfo( NodeKind::TERRAIN )._nodeName, _parentGUID );
            }
        }
        if ( ( confirmed && !isNew ) || created || cancelled )
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void TerrainWidget::drawProperties( const string& folder, const I64 nodeGUID )
    {
        if ( !ImGui::CollapsingHeader( ImGui::LocalisedIconLabel( ICON_FK_TREE, LOCALE_TEXT( "EDITOR_TERRAIN_PANEL" ), "Heights and Ground" ).c_str(), ImGuiTreeNodeFlags_DefaultOpen ) )
        {
            return;
        }

        if ( folder != _editedFolder || _changeCount != _terrainEditor.changeCount() )
        {
            TerrainSettings saved;
            _editable = LoadTerrainSettings( Paths::g_heightmapLocation / folder, saved );

            const bool wasApplying = std::exchange( _isApplying, false );
            const bool refused     = _terrainEditor.failure( folder, _edited._settings ) != nullptr;
            if ( folder != _editedFolder || ( !refused && ( wasApplying || saved != _saved ) ) )
            {
                _edited.reset( saved );
            }
            _editedFolder = folder;
            _changeCount  = _terrainEditor.changeCount();
            _materials    = GroundMaterialNames();
            _saved        = MOV( saved );
        }
        if ( !_editable )
        {
            ImGui::TextWrapped( LOCALE_TEXT( "EDITOR_TERRAIN_NOT_EDITABLE" ), folder.c_str() );
            return;
        }

        ImGui::PushID( "Terrain" );
        const char* blockedReason = _terrainEditor.blockedReason();
        ImGui::BeginDisabled( blockedReason != nullptr );
        drawSettings( _edited, true );
        _panelIsBusy = _edited._newMaterialFor.has_value();

        ImGui::Spacing();
        const bool  changed = _edited._settings != _saved;
        const char* problem = TerrainSettingsProblem( _edited._settings );
        ImGui::BeginDisabled( !changed );
        const bool reverted = Util::CancelButton( LOCALE_TEXT( "EDITOR_TERRAIN_REVERT" ) );
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled( !changed || problem != nullptr );
        const bool applied = Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_APPLY" ) );
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled( problem != nullptr );
        if ( ImGui::Button( LOCALE_TEXT( "EDITOR_TERRAIN_SAVE_AS" ) ) )
        {
            _copyName.reset( folder );
            ImGui::OpenPopup( SaveAsName().c_str() );
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        drawSaveAs( folder, nodeGUID );

        if ( blockedReason != nullptr )
        {
            ImGui::TextWrapped( "%s", blockedReason );
        }
        else if ( const char* reason = changed && problem != nullptr ? problem : _terrainEditor.failure( folder, _edited._settings ) )
        {
            DrawProblem( reason );
        }
        ImGui::TextWrapped( LOCALE_TEXT( "EDITOR_TERRAIN_APPLY_HINT" ), folder.c_str() );
        ImGui::PopID();

        if ( applied )
        {
            _terrainEditor.apply( folder, _saved, _edited._settings );
            _isApplying = true;
        }
        else if ( reverted )
        {
            _edited.reset( _saved );
        }
    }

    void TerrainWidget::drawSaveAs( const string& folder, const I64 nodeGUID )
    {
        const F32 fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize( ImVec2( fontSize * 35.f, 0.f ) );
        if ( !ImGui::BeginPopupModal( SaveAsName().c_str() ) )
        {
            return;
        }

        if ( ImGui::IsWindowAppearing() )
        {
            ImGui::SetKeyboardFocusHere();
        }
        _copyName.draw();
        ImGui::TextWrapped( LOCALE_TEXT( "EDITOR_TERRAIN_SAVE_AS_HINT" ), folder.c_str() );

        const char* problem   = _copyName._problem != nullptr ? _copyName._problem : _terrainEditor.blockedReason();
        const bool  cancelled = Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( fontSize * 8.f, 0.f ) ) || ImGui::IsKeyPressed( ImGuiKey_Escape );
        ImGui::SameLine();
        ImGui::BeginDisabled( problem != nullptr );
        const bool pressedEnter = ImGui::IsKeyPressed( ImGuiKey_Enter ) || ImGui::IsKeyPressed( ImGuiKey_KeypadEnter );
        const bool confirmed    = ( Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_SAVE" ), ImVec2( fontSize * 8.f, 0.f ) ) || pressedEnter ) && problem == nullptr && !cancelled;
        ImGui::EndDisabled();
        DrawProblem( problem );

        if ( confirmed )
        {
            _terrainEditor.saveAs( folder, _copyName._text, _saved, _edited._settings, nodeGUID );
        }
        if ( confirmed || cancelled )
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void TerrainWidget::drawSettings( Form& form, const bool hasHeights )
    {
        TerrainSettings& settings = form._settings;

        ImGui::SeparatorText( LOCALE_TEXT( "EDITOR_TERRAIN_HEIGHTS" ) );
        I32 source = to_base( settings._heightSource );
        if ( hasHeights )
        {
            ImGui::RadioButton( LOCALE_TEXT( "EDITOR_TERRAIN_HEIGHTS_KEEP" ), &source, to_base( TerrainHeightSource::CURRENT ) );
            ImGui::SameLine();
        }
        ImGui::RadioButton( LOCALE_TEXT( "EDITOR_TERRAIN_HEIGHTS_FLAT" ), &source, to_base( TerrainHeightSource::FLAT ) );
        ImGui::SameLine();
        ImGui::RadioButton( LOCALE_TEXT( "EDITOR_TERRAIN_HEIGHTS_FROM_FILE" ), &source, to_base( TerrainHeightSource::FILE ) );
        settings._heightSource = static_cast<TerrainHeightSource>( source );
        if ( settings._heightSource == TerrainHeightSource::FILE )
        {
            DrawFieldLabel( LOCALE_TEXT( "EDITOR_TERRAIN_HEIGHTMAP" ) );
            form._images.draw( LOCALE_TEXT( "EDITOR_TERRAIN_HEIGHTMAP_HINT" ),
                               { LOCALE_TEXT( "EDITOR_TERRAIN_FILTER_HEIGHTMAPS" ), "png;raw;r16" },
                               LOCALE_TEXT( "EDITOR_TERRAIN_PICK_HEIGHTMAP" ),
                               Paths::g_heightmapLocation,
                               settings._heightFile );
        }
        DrawSize( settings._side );
        DrawFieldLabel( LOCALE_TEXT( "EDITOR_TERRAIN_LOWEST" ) );
        Util::InputFloat( "##Lowest", &settings._altitudeRange.x, 0.f, 0.f, "%.2f" );
        DrawFieldLabel( LOCALE_TEXT( "EDITOR_TERRAIN_HIGHEST" ) );
        Util::InputFloat( "##Highest", &settings._altitudeRange.y, 0.f, 0.f, "%.2f" );

        size_t removed = settings._blendMaps.size();
        for ( size_t i = 0u; i < settings._blendMaps.size(); ++i )
        {
            TerrainBlendMap& blendMap = settings._blendMaps[i];
            ImGui::PushID( to_I32( i ) );
            ImGui::SeparatorText( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_BLEND_MAP_N" ), i + 1u ).c_str() );
            const char* hint = blendMap._file.empty() ? LOCALE_TEXT( "EDITOR_TERRAIN_NO_BLEND_IMAGE" ) : blendMap._file.c_str();
            DrawFieldLabel( LOCALE_TEXT( "EDITOR_TERRAIN_IMAGE" ) );
            form._images.draw( hint,
                               { LOCALE_TEXT( "EDITOR_TERRAIN_FILTER_IMAGES" ), "png;tga;jpg" },
                               LOCALE_TEXT( "EDITOR_TERRAIN_PICK_BLEND_MAP" ),
                               Paths::g_heightmapLocation,
                               blendMap._source );
            drawLayers( form, i );
            if ( settings._blendMaps.size() > 1u && ImGui::Button( ImGui::LocalisedIconLabel( ICON_FK_TRASH, LOCALE_TEXT( "EDITOR_TERRAIN_REMOVE_BLEND_MAP" ) ).c_str() ) )
            {
                removed = i;
            }
            ImGui::PopID();
        }
        if ( removed < settings._blendMaps.size() )
        {
            settings._blendMaps.erase( settings._blendMaps.begin() + removed );
            form._images.forgetDialog();
        }

        ImGui::Spacing();
        ImGui::BeginDisabled( settings._blendMaps.size() >= Config::Terrain::MAX_BLEND_MAPS );
        if ( ImGui::Button( ImGui::LocalisedIconLabel( ICON_FK_PLUS, LOCALE_TEXT( "EDITOR_TERRAIN_ADD_BLEND_MAP" ) ).c_str() ) )
        {
            settings._blendMaps.emplace_back();
        }
        ImGui::EndDisabled();

        if ( form._newMaterialFor.has_value() )
        {
            if ( const std::optional<string> created = _newMaterial.drawDialog() )
            {
                const auto [blendMapIndex, channel] = *form._newMaterialFor;
                _materials = GroundMaterialNames();
                settings._blendMaps[blendMapIndex]._layers[channel]._material = *created;
            }
            if ( !_newMaterial.isOpen() )
            {
                form._newMaterialFor.reset();
            }
        }
    }

    void TerrainWidget::drawLayers( Form& form, const size_t blendMapIndex )
    {
        constexpr std::array<U64, 4> CHANNEL_KEYS
        {
            _ID( "EDITOR_TERRAIN_CHANNEL_RED" ),
            _ID( "EDITOR_TERRAIN_CHANNEL_GREEN" ),
            _ID( "EDITOR_TERRAIN_CHANNEL_BLUE" ),
            _ID( "EDITOR_TERRAIN_CHANNEL_ALPHA" )
        };

        if ( !ImGui::BeginTable( "Layers", 3, ImGuiTableFlags_SizingStretchProp ) )
        {
            return;
        }
        ImGui::TableSetupColumn( LOCALE_TEXT( "EDITOR_TERRAIN_CHANNEL" ), ImGuiTableColumnFlags_WidthFixed );
        ImGui::TableSetupColumn( LOCALE_TEXT( "EDITOR_TERRAIN_GROUND_MATERIAL" ), ImGuiTableColumnFlags_WidthStretch, 2.f );
        ImGui::TableSetupColumn( LOCALE_TEXT( "EDITOR_TERRAIN_TILE_SIZE" ), ImGuiTableColumnFlags_WidthStretch, 1.f );
        ImGui::TableHeadersRow();

        for ( size_t channel = 0u; channel < CHANNEL_KEYS.size(); ++channel )
        {
            TerrainGroundLayer& layer = form._settings._blendMaps[blendMapIndex]._layers[channel];
            ImGui::PushID( to_I32( channel ) );

            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( Locale::Get( CHANNEL_KEYS[channel], false ) );

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth( -FLT_MIN );
            bool createMaterial = false;
            if ( Util::BeginCombo( "##material", layer._material.empty() ? LOCALE_TEXT( "EDITOR_COMMON_NONE" ) : layer._material.c_str() ) )
            {
                if ( ImGui::Selectable( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_COMMON_NONE" ), "None" ).c_str(), layer._material.empty() ) )
                {
                    layer._material.clear();
                }
                createMaterial = ImGui::Selectable( ImGui::LocalisedIconLabel( ICON_FK_PLUS, LOCALE_TEXT( "EDITOR_GROUND_NEW" ), "New" ).c_str() );
                ImGui::Separator();
                for ( const string& material : _materials )
                {
                    if ( ImGui::Selectable( material.c_str(), material == layer._material ) )
                    {
                        layer._material = material;
                    }
                }
                ImGui::EndCombo();
            }
            if ( createMaterial )
            {
                _newMaterial.openDialog();
                form._newMaterialFor = { blendMapIndex, channel };
            }

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth( -FLT_MIN );
            ImGui::BeginDisabled( layer._material.empty() );
            F32 tileSize = layer._tileSize.s;
            if ( Util::InputFloat( "##tileSize", &tileSize, 0.f, 0.f, "%.2f" ) )
            {
                layer._tileSize.set( tileSize );
            }
            if ( ImGui::IsItemDeactivatedAfterEdit() )
            {
                layer._tileSize.set( std::max( tileSize, MIN_TILE_SIZE ) );
            }
            ImGui::EndDisabled();

            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}
