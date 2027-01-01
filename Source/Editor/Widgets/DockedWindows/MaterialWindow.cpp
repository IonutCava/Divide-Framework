// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MaterialWindow.h"

#include "Headers/PropertyWindowEdits.h"
#include "Headers/RenderStateUndo.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/UndoManager.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/DisplayWindow.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Scenes/Headers/Scene.h"
#include "Utility/Headers/ImageTools.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        constexpr U64 SHADING_MODE_KEYS[] =
        {
            _ID( "EDITOR_MAT_SHADING_FLAT" ), _ID( "EDITOR_MAT_SHADING_TOON" ),
            _ID( "EDITOR_MAT_SHADING_PBR_MR" ), _ID( "EDITOR_MAT_SHADING_PBR_SG" ),
            _ID( "EDITOR_COMMON_NONE" )
        };
        static_assert( std::size( SHADING_MODE_KEYS ) == to_base( ShadingMode::COUNT ) + 1u );

        constexpr U64 BUMP_METHOD_KEYS[] =
        {
            _ID( "EDITOR_COMMON_NONE" ), _ID( "EDITOR_MAT_BUMP_NORMAL_MAP" ),
            _ID( "EDITOR_MAT_BUMP_PARALLAX" ), _ID( "EDITOR_MAT_BUMP_PARALLAX_OCCLUSION" ),
            _ID( "EDITOR_COMMON_NONE" )
        };
        static_assert( std::size( BUMP_METHOD_KEYS ) == to_base( BumpMethod::COUNT ) + 1u );

        constexpr U64 WRAP_KEYS[] =
        {
            _ID( "EDITOR_MAT_WRAP_STRETCH" ), _ID( "EDITOR_MAT_WRAP_BORDER" ), _ID( "EDITOR_MAT_WRAP_REPEAT" ),
            _ID( "EDITOR_MAT_WRAP_MIRROR" ), _ID( "EDITOR_MAT_WRAP_MIRROR_ONCE" )
        };
        static_assert( std::size( WRAP_KEYS ) == to_base( TextureWrap::COUNT ) );

        constexpr U64 FILTER_KEYS[] = { _ID( "EDITOR_MAT_FILTER_SMOOTH" ), _ID( "EDITOR_MAT_FILTER_PIXELATED" ) };
        static_assert( std::size( FILTER_KEYS ) == to_base( TextureFilter::COUNT ) );

        constexpr U64 OPERATION_KEYS[] =
        {
            _ID( "EDITOR_MAT_OP_NOT_USED" ), _ID( "EDITOR_MAT_OP_MULTIPLY" ), _ID( "EDITOR_MAT_OP_ADD" ),
            _ID( "EDITOR_MAT_OP_SUBTRACT" ), _ID( "EDITOR_MAT_OP_DIVIDE" ), _ID( "EDITOR_MAT_OP_SMOOTH_ADD" ),
            _ID( "EDITOR_MAT_OP_SIGNED_ADD" ), _ID( "EDITOR_MAT_OP_DECAL" ), _ID( "EDITOR_MAT_OP_REPLACE" ),
            _ID( "EDITOR_COMMON_NONE" )
        };
        static_assert( std::size( OPERATION_KEYS ) == to_base( TextureOperation::COUNT ) + 1u );

        constexpr U64 IMAGE_KEYS[] =
        {
            _ID( "EDITOR_MAT_IMG_ALBEDO" ), _ID( "EDITOR_MAT_IMG_OPACITY" ), _ID( "EDITOR_MAT_IMG_NORMAL" ),
            _ID( "EDITOR_MAT_IMG_HEIGHT" ), _ID( "EDITOR_MAT_IMG_SPECULAR" ), _ID( "EDITOR_MAT_IMG_METALLIC" ),
            _ID( "EDITOR_MAT_IMG_ROUGHNESS" ), _ID( "EDITOR_MAT_IMG_OCCLUSION" ), _ID( "EDITOR_MAT_IMG_EMISSIVE" ),
            _ID( "EDITOR_MAT_IMG_SECOND_ALBEDO" )
        };
        static_assert( std::size( IMAGE_KEYS ) == to_base( TextureSlot::COUNT ) );

        constexpr U64 SETTING_KEYS[] =
        {
            _ID( "EDITOR_MAT_SET_SHADING" ), _ID( "EDITOR_MAT_SET_BASE_COLOUR" ), _ID( "EDITOR_MAT_SET_EMISSIVE" ),
            _ID( "EDITOR_MAT_SET_AMBIENT" ), _ID( "EDITOR_MAT_SET_SPECULAR" ), _ID( "EDITOR_MAT_SET_GLOSSINESS" ),
            _ID( "EDITOR_MAT_SET_SPECULAR_STRENGTH" ), _ID( "EDITOR_MAT_SET_IOR" ), _ID( "EDITOR_MAT_SET_SPECULAR_TINT" ),
            _ID( "EDITOR_MAT_SET_METALLIC" ), _ID( "EDITOR_MAT_SET_ROUGHNESS" ), _ID( "EDITOR_MAT_SET_OCCLUSION" ),
            _ID( "EDITOR_MAT_SET_OCCLUSION_STRENGTH" ), _ID( "EDITOR_MAT_SET_NORMAL_SCALE" ), _ID( "EDITOR_MAT_SET_RELIEF" ),
            _ID( "EDITOR_MAT_SET_PARALLAX_DEPTH" ), _ID( "EDITOR_MAT_SET_PARALLAX_SHADOWS" ), _ID( "EDITOR_MAT_SET_PARALLAX_DEPTH_OFFSET" ),
            _ID( "EDITOR_MAT_SET_PARALLAX_CLIP_UV" ), _ID( "EDITOR_MAT_SET_PARALLAX_CURVATURE" ),
            _ID( "EDITOR_MAT_SET_TRANSMISSION" ), _ID( "EDITOR_MAT_SET_SEE_THROUGH" ),
            _ID( "EDITOR_MAT_SET_DROP_CLEAR_TEXELS" ), _ID( "EDITOR_MAT_SET_CUT_OUT" ), _ID( "EDITOR_MAT_SET_CUTOUT_EDGE" ),
            _ID( "EDITOR_MAT_SET_IGNORE_ALBEDO_ALPHA" ), _ID( "EDITOR_MAT_SET_ALBEDO_ALPHA_OPACITY" ), _ID( "EDITOR_MAT_SET_DOUBLE_SIDED" ),
            _ID( "EDITOR_MAT_SET_RECEIVES_SHADOWS" ), _ID( "EDITOR_MAT_SET_DECAL_LAYERS" ), _ID( "EDITOR_MAT_SET_STEADY_HIGHLIGHTS" ),
            _ID( "EDITOR_MAT_SET_REFLECTION" ), _ID( "EDITOR_MAT_SET_ROUGH_REFLECTIONS" ), _ID( "EDITOR_MAT_SET_REFRACTION" )
        };
        static_assert( std::size( SETTING_KEYS ) == to_base( MaterialSetting::COUNT ) );

        [[nodiscard]] const char* ShadingModeName( const ShadingMode mode )
        {
            return Locale::Get( SHADING_MODE_KEYS[to_base( mode )], false );
        }

        [[nodiscard]] const char* BumpMethodName( const BumpMethod method )
        {
            return Locale::Get( BUMP_METHOD_KEYS[to_base( method )], false );
        }

        [[nodiscard]] const char* OperationName( const TextureOperation op )
        {
            return Locale::Get( OPERATION_KEYS[to_base( op )], false );
        }

        [[nodiscard]] const char* WrapName( const TextureWrap wrap )
        {
            return Locale::Get( WRAP_KEYS[to_base( wrap )], false );
        }

        [[nodiscard]] const char* FilterName( const TextureFilter filter )
        {
            return Locale::Get( FILTER_KEYS[to_base( filter )], false );
        }

        [[nodiscard]] const char* ImageName( const size_t idx )
        {
            return Locale::Get( IMAGE_KEYS[idx], false );
        }

        [[nodiscard]] const char* SettingName( const size_t idx )
        {
            return Locale::Get( SETTING_KEYS[idx], false );
        }

        /// COUNT if the settings are not those of an image
        [[nodiscard]] TextureSlot ImageOf( const U64 settings )
        {
            const I32 index = std::countr_zero( settings ) - to_I32( to_base( MaterialSetting::COUNT ) );
            return index < 0 ? TextureSlot::COUNT : static_cast<TextureSlot>( index );
        }

        /// What the owner says the slot holds, or else the usual name
        [[nodiscard]] const char* ImageName( const Material& material, const TextureSlot slot )
        {
            const char* label = material.getTextureInfo( slot )._label;
            return label != nullptr ? label : ImageName( to_base( slot ) );
        }

        [[nodiscard]] bool HasOperation( const Material& material, const TextureSlot slot )
        {
            const bool isCombined = slot == TextureSlot::UNIT0 || slot == TextureSlot::UNIT1 || slot == TextureSlot::SPECULAR;
            return isCombined && material.getTexture( slot ) != INVALID_HANDLE<Texture>;
        }

        /// Values the shader doesn't read, because a texture replaces them
        [[nodiscard]] U64 ReplacedSettings( const Material& material )
        {
            using enum MaterialSetting;
            const auto bitIfReplaced = [&material]( const MaterialSetting setting, const TextureSlot slot )
            {
                return material.textureReplacesFactor( slot ) ? MaterialSettingBit( setting ) : 0u;
            };
            return bitIfReplaced( SPECULAR, TextureSlot::SPECULAR ) | bitIfReplaced( METALLIC, TextureSlot::METALNESS ) |
                   bitIfReplaced( ROUGHNESS, TextureSlot::ROUGHNESS ) | bitIfReplaced( OCCLUSION, TextureSlot::OCCLUSION );
        }

        [[nodiscard]] RenderingComponent* MaterialOwner( SceneGraphNode* node )
        {
            RenderingComponent* rendering = node == nullptr ? nullptr : node->get<RenderingComponent>();
            return rendering != nullptr && rendering->getMaterialInstance() != INVALID_HANDLE<Material> ? rendering : nullptr;
        }

        /// False if the scene file leaves out the material or the whole object, such as a tree of a terrain
        [[nodiscard]] bool IsSaved( const RenderingComponent& owner )
        {
            return owner.parentSGN()->savedWithScene() && !Get( owner.getMaterialInstance() )->ignoreXMLData();
        }

        /// False once the material is destroyed, when Get() can no longer be used
        [[nodiscard]] bool IsLoaded( const Handle<Material> material )
        {
            return material != INVALID_HANDLE<Material> && ResourceCache::Inspect( material )._state != ResourceState::RES_UNKNOWN;
        }

        /// The node itself if it has a material, or else those below it, such as the parts of a model
        void AppendMaterialOwners( SceneGraphNode& node, vector<I64>& nodeGUIDs )
        {
            if ( MaterialOwner( &node ) != nullptr )
            {
                nodeGUIDs.push_back( node.getGUID() );
                return;
            }

            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                AppendMaterialOwners( *children._data[i], nodeGUIDs );
            }
        }

        void Tooltip( const char* text )
        {
            if ( text != nullptr && ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "%s", text );
            }
        }

        template<typename Enum>
        [[nodiscard]] bool EnumCombo( Enum& value, const auto& nameOf )
        {
            if ( !Util::BeginCombo( "##value", nameOf( value ) ) )
            {
                return false;
            }

            const Enum previous = value;
            for ( U8 i = 0u; i < to_base( Enum::COUNT ); ++i )
            {
                const Enum entry = static_cast<Enum>( i );
                const bool selected = entry == previous;
                if ( ImGui::Selectable( nameOf( entry ), selected ) )
                {
                    value = entry;
                }
                if ( selected )
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
            return value != previous;
        }

        [[nodiscard]] bool Toggle( bool& value )
        {
            return ImGui::Checkbox( "##value", &value );
        }

        [[nodiscard]] bool BumpMethodCombo( BumpMethod& value )
        {
            if ( !Util::BeginCombo( "##value", BumpMethodName( value ) ) )
            {
                return false;
            }

            const BumpMethod previous = value;
            for ( const BumpMethod method : { BumpMethod::NONE, BumpMethod::NORMAL, BumpMethod::PARALLAX_OCCLUSION } )
            {
                if ( ImGui::Selectable( BumpMethodName( method ), method == previous ) )
                {
                    value = method;
                }
            }
            ImGui::EndCombo();
            return value != previous;
        }

        [[nodiscard]] bool UnitSlider( F32& value )
        {
            return Util::SliderFloat( "##value", &value, 0.f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp );
        }

        [[nodiscard]] bool DragField( F32& value, const F32 speed, const F32 min, const F32 max, const ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp )
        {
            return Util::DragScalar( "##value",                      //label
                                     ImGuiDataType_Float,            //dataType
                                     &value,                         //data
                                     speed,                          //speed
                                     &min,                           //min
                                     &max,                           //max
                                     "%.3f",                         //format
                                     flags );                        //flags
        }

        /// A name with one field for each value
        template<typename Value, size_t Count>
        [[nodiscard]] bool FieldRow( const char* label, const std::span<Value, Count> values, const auto& drawField )
        {
            const F32 left = ImGui::GetCursorPosX();
            const F32 spacing = ImGui::GetStyle().ItemInnerSpacing.x;
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( label );
            ImGui::SameLine();
            ImGui::SetCursorPosX( left + ImGui::GetFontSize() * 4.5f );
            const F32 count = to_F32( values.size() );
            const F32 width = ( ImGui::GetContentRegionAvail().x - spacing * ( count - 1.f ) ) / count;

            bool changed = false;
            ImGui::PushID( label );
            for ( size_t i = 0u; i < values.size(); ++i )
            {
                if ( i > 0u )
                {
                    ImGui::SameLine( 0.f, spacing );
                }
                ImGui::PushID( to_I32( i ) );
                ImGui::SetNextItemWidth( width );
                changed = drawField( values[i] ) || changed;
                ImGui::PopID();
            }
            ImGui::PopID();
            return changed;
        }

        [[nodiscard]] bool DragRow( const char* label, const std::span<F32> values, const F32 speed )
        {
            return FieldRow( label, values, [speed]( F32& value )
            {
                return Util::DragScalar( "##value",           //label
                                         ImGuiDataType_Float, //dataType
                                         &value,              //data
                                         speed,               //speed
                                         nullptr,             //min
                                         nullptr,             //max
                                         "%.3f" );            //format
            } );
        }

        /// A swatch that opens the colour picker, followed by the channels
        [[nodiscard]] bool ColourField( F32* channels, const I32 count )
        {
            constexpr ImGuiColorEditFlags FLAGS = ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float;
            std::array<F32, 4> previous{};
            std::copy_n( channels, count, previous.begin() );
            bool changed = count == 4 ? ImGui::ColorEdit4( "##picker", channels, FLAGS | ImGuiColorEditFlags_AlphaPreviewHalf )
                                      : ImGui::ColorEdit3( "##picker", channels, FLAGS );
            ImGui::SameLine( 0.f, ImGui::GetStyle().ItemInnerSpacing.x );
            ImGui::SetNextItemWidth( -FLT_MIN );
            changed = Util::InputScalarN( "##channels", ImGuiDataType_Float, channels, count ) || changed;
            for ( I32 i = 0; i < count; ++i )
            {
                channels[i] = std::isfinite( channels[i] ) ? std::max( channels[i], 0.f ) : previous[i]; // ImGui also reads "nan" and "inf"
            }
            return changed;
        }

        using Look = MaterialWindow::Look;

        [[nodiscard]] UndoEntry<Look> LookUndo( const char*            name,
                                                const I64              ownerGUID,
                                                const Handle<Material> material,
                                                const Look&            before,
                                                const Look&            after,
                                                const U64              settings )
        {
            UndoEntry<Look> undo{};
            undo._name = name;
            undo._oldVal = before;
            undo._newVal = after;
            undo._ownerGUID = ownerGUID;
            undo._dataSetter = [material, settings]( const Look& look ) { look->applyTo( *Get( material ), settings ); };
            return undo;
        }

        [[nodiscard]] bool IsColourPickerOpen()
        {
            ImGui::PushID( "##picker" );
            const bool open = ImGui::IsPopupOpen( "picker" );
            ImGui::PopID();
            return open;
        }

        [[nodiscard]] F32 Strength( const FColour3& colour )
        {
            return std::max( { colour.r, colour.g, colour.b } );
        }

        /// Combines and places the image like the one it replaces
        void SetImage( Material& material, const TextureSlot slot, const Handle<Texture> image )
        {
            const Material::TextureInfo previous = material.getTextureInfo( slot );
            if ( previous._ptr != INVALID_HANDLE<Texture> )
            {
                material.overrideTexture( slot, image, previous._sampler, previous._operation, previous._useInGeometryPasses );
                return;
            }

            material.overrideTexture( slot, image, {}, TextureOperation::MULTIPLY );
            material.setTextureUVMapping( slot, 0u, {} );
            // The image would have no effect without these
            Material::Properties& properties = material.properties();
            if ( slot == TextureSlot::NORMALMAP && properties.bumpMethod() == BumpMethod::NONE )
            {
                properties.bumpMethod( BumpMethod::NORMAL );
            }
            if ( slot == TextureSlot::EMISSIVE && Strength( properties.emissive() ) <= 0.f )
            {
                properties.emissive( FColour3{ 1.f } );
            }
        }

        [[nodiscard]] bool BeginFields( const char* id )
        {
            if ( !ImGui::BeginTable( id, 3, ImGuiTableFlags_None ) )
            {
                return false;
            }

            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 fontSize = ImGui::GetFontSize();
            const F32 labelWidth = std::min( fontSize * 10.f, ImGui::GetContentRegionAvail().x * 0.4f );
            const F32 buttonWidth = ImGui::CalcTextSize( ICON_FK_UNDO ).x + style.FramePadding.x * 2.f;
            ImGui::TableSetupColumn( "##label", ImGuiTableColumnFlags_WidthFixed, labelWidth );
            ImGui::TableSetupColumn( "##value", ImGuiTableColumnFlags_WidthStretch );
            ImGui::TableSetupColumn( "##button", ImGuiTableColumnFlags_WidthFixed, buttonWidth );
            return true;
        }

        void DrawLabel( const char* label, const char* tooltip, const bool changed )
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            const F32 fontSize = ImGui::GetFontSize();
            if ( changed )
            {
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const ImVec2 centre{ pos.x + fontSize * 0.25f, pos.y + ImGui::GetFrameHeight() * 0.5f };
                ImGui::GetWindowDrawList()->AddCircleFilled( centre, fontSize * 0.2f, ImGui::GetColorU32( Util::ThemeColours::Current()._accent ) );
            }
            ImGui::SetCursorPosX( ImGui::GetCursorPosX() + fontSize * 0.6f );
            ImGui::TextUnformatted( label );
            Tooltip( tooltip );
            ImGui::TableNextColumn();
        }

        [[nodiscard]] const char* SurfaceKind( const Material& material )
        {
            const Material::Properties& properties = material.properties();
            if ( properties.overrides().alphaTested() )
            {
                return LOCALE_TEXT( "EDITOR_MAT_SURFACE_CUTOUT" );
            }
            return material.hasTransparency() ? LOCALE_TEXT( "EDITOR_MAT_SURFACE_SEE_THROUGH" ) : LOCALE_TEXT( "EDITOR_MAT_SURFACE_OPAQUE" );
        }
    }

    MaterialWindow::MaterialWindow( Editor& parent, PlatformContext& context, const Descriptor& descriptor )
        : DockedWindow( parent, descriptor )
        , PlatformContextComponent( context )
        , _preview( parent )
        , _imagePicker( context )
    {
    }

    const char* MaterialWindow::ShadingName( const Material& material )
    {
        return material.hasOwnShaders()
            ? Locale::Get( _ID( "EDITOR_MAT_SHADING_OWN_SHADERS" ), false, "Own shaders" )
            : ShadingModeName( material.properties().shadingMode() );
    }

    void MaterialWindow::onRemoveComponent( const EditorComponent& comp )
    {
        const I64 guid = comp.getGUID();
        if ( guid == _ownerGUID )
        {
            _pendingEdit = {};
            showMaterial( nullptr );
        }
        erase_if( _savedLooks, [guid]( const SavedLook& saved ) { return saved._ownerGUID == guid; } );
    }

    void MaterialWindow::onUnloadScene()
    {
        _copied.reset();
        _imagePicker.clear();
    }

    void MaterialWindow::update()
    {
        if ( _pendingEdit._held )
        {
            return; // A new texture would split the drag into two undo steps
        }

        while ( const std::optional<MaterialImagePicker::Image> image = _imagePicker.takeLoaded() )
        {
            useImage( *image );
        }
        if ( const char* problem = _imagePicker.takeProblem() )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _parent, problem, Time::SecondsToMilliseconds<F32>( 5 ), true );
        }
    }

    void MaterialWindow::editMaterial( const I64 nodeGUID )
    {
        updateTarget();
        if ( std::ranges::find( _targets, nodeGUID ) == _targets.end() )
        {
            _targets.assign( { nodeGUID } );
        }
        _targetNode = nodeGUID;
        ImGui::SetWindowFocus( descriptor().name.c_str() );
    }

    vector<MaterialWindow::SavedLook> MaterialWindow::looksToSave() const
    {
        vector<SavedLook> looks;
        looks.reserve( _savedLooks.size() );
        for ( const SavedLook& saved : _savedLooks )
        {
            const RenderingComponent* owner = materialOwner( saved._nodeGUID );
            if ( owner != nullptr && owner->getMaterialInstance() == saved._material && IsSaved( *owner ) )
            {
                SavedLook& look = looks.emplace_back( saved );
                look._look = std::make_shared<const MaterialAppearance>( *Get( saved._material ) );
            }
        }
        return looks;
    }

    void MaterialWindow::onSceneSaved( const vector<SavedLook>& looks )
    {
        for ( SavedLook& saved : _savedLooks )
        {
            const auto it = std::ranges::find( looks, saved._material, &SavedLook::_material );
            if ( it != looks.end() )
            {
                saved._look = it->_look;
            }
        }
    }

    Scene& MaterialWindow::activeScene() const
    {
        return *context().kernel().projectManager()->activeProject()->getActiveScene();
    }

    RenderingComponent* MaterialWindow::materialOwner( const I64 nodeGUID ) const
    {
        return MaterialOwner( activeScene().sceneGraph()->findNodeByGUID( nodeGUID ) );
    }

    const char* MaterialWindow::nodeName( const I64 nodeGUID ) const
    {
        const SceneGraphNode* node = activeScene().sceneGraph()->findNodeByGUID( nodeGUID );
        return node != nullptr ? node->name().c_str() : "";
    }

    vector<I64> MaterialWindow::selectedOwners() const
    {
        vector<I64> owners;
        for ( const I64 nodeGUID : _selection )
        {
            SceneGraphNode* node = activeScene().sceneGraph()->findNodeByGUID( nodeGUID );
            if ( node != nullptr && node->parent() != nullptr )
            {
                AppendMaterialOwners( *node, owners );
            }
        }
        // A model and its parts may be selected together
        std::unordered_set<I64> seen;
        erase_if( owners, [&seen]( const I64 nodeGUID ) { return !seen.insert( nodeGUID ).second; } );
        return owners;
    }

    void MaterialWindow::findPasteRecipients()
    {
        _recipients = selectedOwners();
        const size_t ownerCount = _recipients.size();
        erase_if( _recipients, [this]( const I64 nodeGUID ) { return !_copied->fits( *Get( materialOwner( nodeGUID )->getMaterialInstance() ) ); } );
        _leftOut = ownerCount - _recipients.size();
        for ( const I64 nodeGUID : _selection )
        {
            SceneGraphNode* node = activeScene().sceneGraph()->findNodeByGUID( nodeGUID );
            vector<I64> owners;
            if ( node != nullptr )
            {
                AppendMaterialOwners( *node, owners );
            }
            _leftOut += owners.empty() ? 1u : 0u;
        }
    }

    vector<I64> MaterialWindow::sharingOwners() const
    {
        vector<I64> owners;
        const SceneGraph& sceneGraph = *activeScene().sceneGraph();
        const Handle<Material> baseMaterial = Get( _material )->baseMaterial();
        if ( baseMaterial == INVALID_HANDLE<Material> )
        {
            return owners;
        }

        for ( SceneGraphNode* node : sceneGraph.getNodesByType( sceneGraph.findNodeByGUID( _targetNode )->getNode().type() ) )
        {
            const RenderingComponent* owner = MaterialOwner( node );
            const Material* material = owner != nullptr ? Get( owner->getMaterialInstance() ) : nullptr;
            if ( material != nullptr && node->getGUID() != _targetNode && material->baseMaterial() == baseMaterial && !material->unique() )
            {
                owners.push_back( node->getGUID() );
            }
        }
        return owners;
    }

    void MaterialWindow::updateTarget()
    {
        const Selections& selections = activeScene().getCurrentSelection();
        const std::span<const I64> selected{ selections._selections.data(), selections._selectionCount };
        const bool selectionChanged = !std::ranges::equal( selected, _selection );
        if ( selectionChanged )
        {
            _selection.assign( selected.data(), selected.data() + selected.size() );
            _targetsOutdated = true;
        }
        const bool hasTarget = materialOwner( _targetNode ) != nullptr;
        if ( _pinned && hasTarget )
        {
            return;
        }

        _pinned = false;
        // The parts of a new model may still be loading
        constexpr D64 SECONDS_PER_SEARCH = 0.5;
        const bool searchAgain = !hasTarget && !_selection.empty() && ImGui::GetTime() - _lastSearch >= SECONDS_PER_SEARCH;
        if ( _targetsOutdated || searchAgain )
        {
            _targetsOutdated = false;
            _lastSearch = ImGui::GetTime();
            _targets = selectedOwners();
            if ( std::ranges::find( _targets, _targetNode ) == _targets.end() )
            {
                _targetNode = _targets.empty() ? I64{ -1 } : _targets.front();
            }
        }
    }

    void MaterialWindow::showMaterial( RenderingComponent* owner )
    {
        const Handle<Material> material = owner != nullptr ? owner->getMaterialInstance() : INVALID_HANDLE<Material>;
        if ( material == _material )
        {
            return;
        }

        const I64 ownerGUID = owner != nullptr ? owner->editorComponent().getGUID() : I64{ -1 };
        const bool replaced = ownerGUID == _ownerGUID; // Its undo entries are gone
        if ( !replaced )
        {
            finishPendingEdit();
        }
        _pendingEdit = {};
        _before.reset();
        _saved.reset();
        _material = material;
        _ownerGUID = ownerGUID;
        _previewedImage = TextureSlot::COUNT;
        _scrollToImage = TextureSlot::COUNT;
    }

    void MaterialWindow::finishPendingEdit()
    {
        if ( _pendingEdit._field != 0u )
        {
            const PendingEdit edit = std::exchange( _pendingEdit, {} );
            if ( IsLoaded( _material ) )
            {
                edit._registerUndo();
            }
        }
    }

    bool MaterialWindow::readyForHistory()
    {
        if ( _pendingEdit._held )
        {
            return false;
        }
        finishPendingEdit();
        return true;
    }

    void MaterialWindow::backgroundUpdateInternal()
    {
        if ( !visible() )
        {
            finishPendingEdit();
        }
    }

    MaterialWindow::Look MaterialWindow::savedLook( const RenderingComponent& owner )
    {
        const Handle<Material> material = owner.getMaterialInstance();
        const I64 ownerGUID = owner.editorComponent().getGUID();
        const auto it = std::ranges::find( _savedLooks, ownerGUID, &SavedLook::_ownerGUID );
        SavedLook& saved = it != _savedLooks.end() ? *it : _savedLooks.emplace_back( SavedLook{ ._ownerGUID = ownerGUID, ._nodeGUID = owner.parentSGN()->getGUID() } );
        if ( saved._material != material )
        {
            saved._material = material;
            saved._look = std::make_shared<const MaterialAppearance>( *Get( material ) );
        }
        return saved._look;
    }

    void MaterialWindow::rememberState()
    {
        const Material& material = *Get( _material );
        if ( _before == nullptr || _before->changedSettings( material ) != 0u )
        {
            _before = std::make_shared<const MaterialAppearance>( material );
        }
    }

    void MaterialWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        updateTarget();
        RenderingComponent* owner = materialOwner( _targetNode );
        showMaterial( owner );
        if ( _material == INVALID_HANDLE<Material> )
        {
            ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_MAT_SELECT_OBJECT_HINT" ) );
            return;
        }

        Material& material = *Get( _material );
        if ( _pendingEdit._field == 0u )
        {
            rememberState();
        }
        _pendingEdit._drawn = false;
        _saved = savedLook( *owner );
        _changedSinceSave = _saved->changedSettings( material );

        _isSaved = IsSaved( *owner );
        _locked = !_parent.simulationPaused();
        ImGui::PushID( to_I32( _targetNode ) );
        drawHeader( material );
        ImGui::PopID();
        drawPreview( material );

        // Open groups stay open for the next object, but the field that is being edited doesn't carry over to it
        const auto drawGroup = [this]( const char* label, const ImGuiTreeNodeFlags flags, const auto& drawContent )
        {
            if ( ImGui::CollapsingHeader( label, flags ) )
            {
                ImGui::PushID( to_I32( _targetNode ) );
                drawContent();
                ImGui::PopID();
            }
        };
        const auto drawFields = [&drawGroup]( const char* label, const ImGuiTreeNodeFlags flags, const auto& drawRows )
        {
            drawGroup( label, flags, [label, &drawRows]()
            {
                if ( BeginFields( label ) )
                {
                    drawRows();
                    ImGui::EndTable();
                }
            } );
        };
        if ( ImGui::BeginChild( "##fields" ) )
        {
            constexpr ImGuiTreeNodeFlags OPEN = ImGuiTreeNodeFlags_DefaultOpen;
            drawFields( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_GROUP_SURFACE" ), "Surface" ).c_str(), OPEN, [this, &material]() { drawSurface( material ); } );
            if ( _scrollToImage != TextureSlot::COUNT )
            {
                ImGui::SetNextItemOpen( true );
            }
            drawFields( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_GROUP_TEXTURES" ), "Textures" ).c_str(), OPEN, [this, &material]() { drawImages( material ); } );
            _scrollToImage = TextureSlot::COUNT;
            drawFields( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_GROUP_TRANSPARENCY_RELIEF" ), "Transparency and relief" ).c_str(), ImGuiTreeNodeFlags_None, [this]() { drawTransparencyAndRelief(); } );
            drawFields( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_GROUP_RENDERING" ), "Rendering" ).c_str(), ImGuiTreeNodeFlags_None, [this]() { drawRendering(); } );
            drawGroup( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_GROUP_SHADER_STATES" ), "Shader program and render states" ).c_str(), ImGuiTreeNodeFlags_None, [this, &material]()
            {
                drawShaderProgram( material );
                if ( BeginFields( "##states" ) )
                {
                    drawRenderStates();
                    ImGui::EndTable();
                }
            } );
        }
        ImGui::EndChild();

        if ( !_pendingEdit._drawn )
        {
            finishPendingEdit();
        }
        drawImagePreview( material );
    }

    void MaterialWindow::drawHeader( Material& material )
    {
        constexpr const char* PIN = ICON_FK_THUMB_TACK "##pin";
        const Str<256> revertLabel = ImGui::LocalisedIconLabel( ICON_FK_UNDO, LOCALE_TEXT( "EDITOR_MAT_REVERT_ALL" ) );
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 pinWidth = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize( PIN, nullptr, true ).x;
        const F32 revertWidth = ImGui::CalcTextSize( revertLabel.c_str() ).x + style.FramePadding.x * 2.f;
        ImGui::SetNextItemWidth( -( pinWidth + revertWidth + style.ItemSpacing.x * 2.f ) );
        if ( Util::BeginCombo( "##target", nodeName( _targetNode ) ) )
        {
            ImGuiListClipper clipper;
            clipper.Begin( to_I32( _targets.size() ) );
            while ( clipper.Step() )
            {
                for ( I32 i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i )
                {
                    ImGui::PushID( i );
                    if ( ImGui::Selectable( nodeName( _targets[i] ), _targets[i] == _targetNode ) )
                    {
                        _targetNode = _targets[i];
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndCombo();
        }
        Tooltip( material.resourceName().c_str() );

        ImGui::SameLine();
        ImGui::Checkbox( PIN, &_pinned );
        Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_PIN" ) );

        ImGui::SameLine();
        ImGui::BeginDisabled( _locked || _changedSinceSave == 0u );
        if ( ImGui::Button( revertLabel.c_str() ) )
        {
            applyLook( LOCALE_TEXT( "EDITOR_MAT_UNDO_REVERT" ), _saved, MaterialAppearance::ALL_SETTINGS, { &_targetNode, 1u } );
        }
        ImGui::EndDisabled();
        Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_REVERT" ) );

        drawSharing( material );

        const I32 changes = std::popcount( _changedSinceSave );
        constexpr RenderStagePass VIEW_PASS{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const bool isBuilding = material.shaderRequested( VIEW_PASS ) && material.shaderPending( VIEW_PASS );
        const char* shaderState = isBuilding ? LOCALE_TEXT( "EDITOR_MAT_BUILDING_SHADER" ) : "";
        ImGui::TextDisabled( "%s, %s%s", ShadingName( material ), SurfaceKind( material ), shaderState );
        if ( changes > 0 )
        {
            const string text = Util::StringFormat( LOCALE_TEXT( "EDITOR_MAT_CHANGED_SINCE_SAVE" ), changes );
            Util::SameLineIfRoom( ImGui::CalcTextSize( text.c_str() ).x );
            ImGui::TextColored( Util::ThemeColours::Current()._accent, "%s", text.c_str() );
        }
        if ( _locked )
        {
            const Str<256> lockedText = ImGui::LocalisedIconLabel( ICON_FK_LOCK, LOCALE_TEXT( "EDITOR_MAT_LOCKED_PLAYING" ) );
            ImGui::TextColored( Util::ThemeColours::Current()._paused, "%s", lockedText.c_str() );
        }
        if ( material.ignoreXMLData() )
        {
            ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_MAT_SELF_SETUP_WARNING" ) );
        }
        else if ( !_isSaved )
        {
            ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_MAT_UNSAVED_OBJECT_WARNING" ) );
        }
        ImGui::Separator();
    }

    void MaterialWindow::drawSharing( Material& material )
    {
        const Str<256> copyLabel = ImGui::LocalisedIconLabel( ICON_FK_FILES_O, LOCALE_TEXT( "EDITOR_COMMON_COPY" ) );
        const Str<256> pasteLabel = ImGui::LocalisedIconLabel( ICON_FK_CLIPBOARD, LOCALE_TEXT( "EDITOR_COMMON_PASTE" ) );
        const char* applyLabel = LOCALE_TEXT( "EDITOR_MAT_APPLY_TO_ALL_BTN" );
        const char* uniqueLabel = LOCALE_TEXT( "EDITOR_MAT_UNIQUE" );
        const ImGuiStyle& style = ImGui::GetStyle();
        const auto buttonWidth = [&style]( const char* label ) { return ImGui::CalcTextSize( label ).x + style.FramePadding.x * 2.f; };

        if ( ImGui::Button( copyLabel.c_str() ) )
        {
            _copied = std::make_shared<const MaterialAppearance>( material );
        }
        Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_COPY" ) );

        Util::SameLineIfRoom( buttonWidth( pasteLabel.c_str() ) );
        ImGui::BeginDisabled( _locked || _copied == nullptr );
        if ( ImGui::Button( pasteLabel.c_str() ) )
        {
            findPasteRecipients();
            const bool onlyTarget = _recipients.empty() || ( _recipients.size() == 1u && _recipients.front() == _targetNode );
            if ( onlyTarget && _leftOut == 0u && _copied->fits( material ) )
            {
                applyLook( LOCALE_TEXT( "EDITOR_MAT_UNDO_PASTE" ), _copied, MaterialAppearance::ALL_SETTINGS, { &_targetNode, 1u } );
            }
            else
            {
                ImGui::OpenPopup( "##paste" );
            }
        }
        ImGui::EndDisabled();
        Tooltip( _copied == nullptr ? LOCALE_TEXT( "EDITOR_MAT_TIP_COPY_FIRST" ) : LOCALE_TEXT( "EDITOR_MAT_TIP_PASTE" ) );

        Util::SameLineIfRoom( buttonWidth( applyLabel ) );
        ImGui::BeginDisabled( _locked );
        if ( ImGui::Button( applyLabel ) )
        {
            _recipients = sharingOwners();
            _applicable = 0u;
            const MaterialAppearance look{ material };
            for ( const I64 nodeGUID : _recipients )
            {
                _applicable |= look.changedSettings( *Get( materialOwner( nodeGUID )->getMaterialInstance() ) );
            }
            _applicable &= ~ReplacedSettings( material );
            _chosen = _applicable & _changedSinceSave;
            ImGui::OpenPopup( "##apply" );
        }
        ImGui::EndDisabled();
        Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_APPLY_ALL" ) );

        Util::SameLineIfRoom( ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize( uniqueLabel ).x );
        ImGui::BeginDisabled( _locked || !_isSaved );
        bool unique = material.unique();
        if ( ImGui::Checkbox( uniqueLabel, &unique ) )
        {
            UndoEntry<bool> undo{};
            undo._name = LOCALE_TEXT( "EDITOR_MAT_UNDO_UNIQUE" );
            undo._oldVal = !unique;
            undo._newVal = unique;
            undo._ownerGUID = _ownerGUID;
            undo._dataSetter = [handle = _material]( const bool& value ) { Get( handle )->unique( value ); };
            _parent.registerUndoEntry( undo );
            material.unique( unique );
        }
        ImGui::EndDisabled();
        Tooltip( _isSaved                   ? LOCALE_TEXT( "EDITOR_MAT_TIP_UNIQUE_SAVED" )
                 : material.ignoreXMLData() ? LOCALE_TEXT( "EDITOR_MAT_TIP_UNIQUE_SELF_SETUP" )
                                            : LOCALE_TEXT( "EDITOR_MAT_TIP_UNIQUE_UNSAVED" ) );

        drawPastePopup( material );
        drawApplyPopup( material );
    }

    void MaterialWindow::drawPreview( const Material& material )
    {
        if ( material.hasOwnShaders() )
        {
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_MAT_NO_PREVIEW_OWN_SHADERS" ) );
            return;
        }

        const F32 fontSize = ImGui::GetFontSize();
        const F32 width = ImGui::GetContentRegionAvail().x;
        const bool beside = width >= fontSize * 46.f;
        if ( !beside && !ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_PREVIEW" ), "Preview" ).c_str(), ImGuiTreeNodeFlags_DefaultOpen ) )
        {
            return;
        }

        constexpr ImGuiWindowFlags FLAGS = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        const bool visible = beside ? ImGui::BeginChild( "##previewBeside", ImVec2( width * 0.36f, 0.f ), ImGuiChildFlags_ResizeX, FLAGS )
                                    : ImGui::BeginChild( "##previewAbove", ImVec2( 0.f, fontSize * 16.f ), ImGuiChildFlags_ResizeY, FLAGS );
        if ( visible )
        {
            _preview.draw( *materialOwner( _targetNode )->parentSGN(), material, *_saved );
        }
        ImGui::EndChild();
        if ( beside )
        {
            ImGui::SameLine();
        }
    }

    void MaterialWindow::drawPastePopup( const Material& material )
    {
        if ( _copied == nullptr || !ImGui::BeginPopup( "##paste" ) )
        {
            return;
        }

        ImGui::BeginDisabled( _locked );
        if ( _copied->fits( material ) && ImGui::Selectable( ImGui::LocalisedLabel( Util::StringFormat( LOCALE_TEXT( "EDITOR_MAT_PASTE_ONLY_TARGET" ), nodeName( _targetNode ) ).c_str(), "target" ).c_str() ) )
        {
            applyLook( LOCALE_TEXT( "EDITOR_MAT_UNDO_PASTE" ), _copied, MaterialAppearance::ALL_SETTINGS, { &_targetNode, 1u } );
        }
        const bool onlyTarget = _recipients.size() == 1u && _recipients.front() == _targetNode;
        const string selectedText = _recipients.size() == 1u ? Util::StringFormat( LOCALE_TEXT( "EDITOR_MAT_PASTE_SELECTED_ONE" ), nodeName( _recipients.front() ) )
                                                             : Util::StringFormat( LOCALE_TEXT( "EDITOR_MAT_PASTE_SELECTED_MANY" ), _recipients.size() );
        if ( !_recipients.empty() && !onlyTarget && ImGui::Selectable( ImGui::LocalisedLabel( selectedText.c_str(), "selected" ).c_str() ) )
        {
            applyLook( LOCALE_TEXT( "EDITOR_MAT_UNDO_PASTE" ), _copied, MaterialAppearance::ALL_SETTINGS, _recipients );
        }
        ImGui::EndDisabled();
        if ( _leftOut > 0u )
        {
            ImGui::TextDisabled( LOCALE_TEXT( "EDITOR_MAT_PASTE_LEFT_OUT" ), _leftOut );
        }
        else if ( !_copied->fits( material ) )
        {
            ImGui::TextDisabled( LOCALE_TEXT( "EDITOR_MAT_PASTE_CANNOT_TAKE" ), nodeName( _targetNode ) );
        }
        ImGui::EndPopup();
    }

    void MaterialWindow::drawApplyPopup( const Material& material )
    {
        if ( !ImGui::BeginPopup( "##apply" ) )
        {
            return;
        }

        const F32 lineHeight = ImGui::GetTextLineHeightWithSpacing();
        if ( _recipients.empty() )
        {
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_MAT_APPLY_NO_OTHERS" ) );
        }
        else if ( _applicable == 0u )
        {
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_MAT_APPLY_ALL_SAME" ) );
        }
        else
        {
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_MAT_APPLY_DIFF_HEADER" ) );
            const F32 rows = std::min( to_F32( std::popcount( _applicable ) ), 8.f );
            if ( ImGui::BeginChild( "##settings", ImVec2( ImGui::GetFontSize() * 18.f, ImGui::GetFrameHeightWithSpacing() * rows ) ) )
            {
                for ( U64 left = _applicable; left != 0u; left &= left - 1u )
                {
                    const I32 index = std::countr_zero( left );
                    const I32 image = index - to_I32( to_base( MaterialSetting::COUNT ) );
                    const U64 setting = U64{ 1u } << index;
                    const string label = image < 0 ? string{ SettingName( to_size( index ) ) } : Util::StringFormat( LOCALE_TEXT( "EDITOR_MAT_TEXTURE_LABEL" ), ImageName( to_size( image ) ) );
                    bool chosen = ( _chosen & setting ) != 0u;
                    if ( ImGui::Checkbox( label.c_str(), &chosen ) )
                    {
                        _chosen ^= setting;
                    }
                }
            }
            ImGui::EndChild();
        }

        if ( !_recipients.empty() )
        {
            const string titleText = Util::StringFormat( LOCALE_TEXT( "EDITOR_MAT_OTHER_OBJECTS" ), _recipients.size() );
            if ( ImGui::TreeNode( ImGui::LocalisedLabel( titleText.c_str(), "objects" ).c_str() ) )
            {
                const F32 rows = std::min( to_F32( _recipients.size() ), 8.f );
                if ( ImGui::BeginChild( "##names", ImVec2( ImGui::GetFontSize() * 18.f, lineHeight * rows ) ) )
                {
                    ImGuiListClipper clipper;
                    clipper.Begin( to_I32( _recipients.size() ), lineHeight );
                    while ( clipper.Step() )
                    {
                        for ( I32 i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i )
                        {
                            ImGui::TextUnformatted( nodeName( _recipients[i] ) );
                        }
                    }
                }
                ImGui::EndChild();
                ImGui::TreePop();
            }
        }

        ImGui::BeginDisabled( _locked || _chosen == 0u );
        if ( ImGui::Button( LOCALE_TEXT( "EDITOR_COMMON_APPLY" ) ) )
        {
            // An undo may have made one of them unique since the popup opened
            erase_if( _recipients, [owners = sharingOwners()]( const I64 nodeGUID ) { return std::ranges::find( owners, nodeGUID ) == owners.end(); } );
            applyLook( LOCALE_TEXT( "EDITOR_MAT_UNDO_APPLY_ALL" ), std::make_shared<const MaterialAppearance>( material ), _chosen, _recipients );
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if ( ImGui::Button( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ) ) )
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void MaterialWindow::trackEdit( const bool changed, const bool held, const bool pickerOpen, const auto& makeRegisterUndo )
    {
        const U32 id = ImGui::GetID( "##edit" );
        if ( changed )
        {
            if ( _pendingEdit._field != id )
            {
                finishPendingEdit();
                _pendingEdit = { ._registerUndo = makeRegisterUndo(), ._field = id };
            }
            Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _parent );
        }
        if ( _pendingEdit._field != id )
        {
            return;
        }

        _pendingEdit._drawn = true;
        _pendingEdit._held = held;
        if ( !held && !pickerOpen )
        {
            finishPendingEdit();
            rememberState();
        }
    }

    void MaterialWindow::registerLookUndo( const char* name, const U64 settings )
    {
        const Material& material = *Get( _material );
        const U64 changes = _before->changedSettings( material ) & settings;
        if ( changes == 0u )
        {
            return;
        }

        const Look after = std::make_shared<const MaterialAppearance>( material );
        _parent.registerUndoEntry( LookUndo( name,        //name
                                             _ownerGUID,  //ownerGUID
                                             _material,   //material
                                             _before,     //before
                                             after,       //after
                                             changes ) ); //settings
    }

    void MaterialWindow::applyLook( const char* name, const Look& look, const U64 settings, const std::span<const I64> nodeGUIDs )
    {
        finishPendingEdit();

        UndoGroup group{};
        group._name = name;
        for ( const I64 nodeGUID : nodeGUIDs )
        {
            RenderingComponent* owner = materialOwner( nodeGUID );
            if ( owner == nullptr )
            {
                continue;
            }

            const Handle<Material> handle = owner->getMaterialInstance();
            const I64 ownerGUID = owner->editorComponent().getGUID();
            Material& material = *Get( handle );
            auto ret = savedLook( *owner );
            DIVIDE_UNUSED( ret );
            const U64 changes = look->changedSettings( material ) & settings;
            if ( changes != 0u )
            {
                const Look before = std::make_shared<const MaterialAppearance>( material );
                const UndoEntry<Look> undo = LookUndo( name,      //name
                                                       ownerGUID, //ownerGUID
                                                       handle,    //material
                                                       before,    //before
                                                       look,      //after
                                                       changes ); //settings
                group._entries.push_back( std::make_shared<UndoEntry<Look>>( undo ) );
                look->applyTo( material, changes );
            }
        }
        _parent.registerUndoGroup( group );
        rememberState();
    }

    void MaterialWindow::useImage( const MaterialImagePicker::Image& image )
    {
        RenderingComponent* owner = materialOwner( image._nodeGUID );
        // Whatever changed the slot since then came later
        const bool isWanted = owner != nullptr && owner->getMaterialInstance() == image._material && Get( image._material )->getTextureInfo( image._slot )._revision == image._slotRevision;
        if ( !isWanted || !_parent.simulationPaused() )
        {
            if ( isWanted )
            {
                Attorney::EditorGeneralWidget::showStatusMessage( _parent, LOCALE_TEXT( "EDITOR_MAT_STATUS_STOP_SIM_CHOOSE_TEX" ), Time::SecondsToMilliseconds<F32>( 5 ), true );
            }
            Handle<Texture> texture = image._texture;
            DestroyResource( texture );
            return;
        }

        finishPendingEdit();
        auto ret = savedLook( *owner );
        DIVIDE_UNUSED( ret );
        Material& material = *Get( image._material );
        const Look before = std::make_shared<const MaterialAppearance>( material );
        SetImage( material, image._slot, image._texture );
        const U64 changes = before->changedSettings( material );
        if ( changes == 0u )
        {
            return;
        }

        const Look after = std::make_shared<const MaterialAppearance>( material );
        _parent.registerUndoEntry( LookUndo( LOCALE_TEXT( "EDITOR_MAT_UNDO_CHOOSE_TEX" ), //name
                                             owner->editorComponent().getGUID(), //ownerGUID
                                             image._material,                    //material
                                             before,                             //before
                                             after,                              //after
                                             changes ) );                        //settings
        Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _parent );
    }

    template<typename DrawValue>
    void MaterialWindow::field( const FieldInfo& info, DrawValue&& drawValue )
    {
        const bool changedSinceSave = ( _changedSinceSave & info._settings ) != 0u;
        const bool replaced = info._replacedBy != TextureSlot::COUNT && Get( _material )->textureReplacesFactor( info._replacedBy );
        const TextureSlot image = ImageOf( info._settings );
        const bool isImage = image != TextureSlot::COUNT;
        const char* label = info._label != nullptr ? info._label : SettingName( to_size( std::countr_zero( info._settings ) ) );
        ImGui::PushID( label );
        DrawLabel( label, info._tooltip, changedSinceSave );
        ImGui::BeginGroup();
        ImGui::SetNextItemWidth( -FLT_MIN );
        ImGui::BeginDisabled( _locked && !isImage );
        const bool changed = !replaced && drawValue();
        ImGui::EndDisabled();
        if ( replaced && ImGui::Button( LOCALE_TEXT( "EDITOR_MAT_SET_BY_TEXTURE" ), ImVec2( -FLT_MIN, 0.f ) ) )
        {
            _scrollToImage = info._replacedBy;
        }
        ImGui::EndGroup();
        const bool held = ImGui::IsItemActive();
        Tooltip( replaced ? LOCALE_TEXT( "EDITOR_MAT_TIP_SET_BY_TEXTURE" ) : nullptr );
        trackEdit( changed, held, IsColourPickerOpen(), [this, name = string{ label }, settings = info._settings]
        {
            return [this, name, settings]
            {
                registerLookUndo( name.c_str(), settings );
            };
        } );

        ImGui::TableNextColumn();
        ImGui::BeginDisabled( _locked || !changedSinceSave );
        if ( ImGui::SmallButton( ICON_FK_UNDO ) )
        {
            applyLook( label, _saved, info._settings, { &_targetNode, 1u } );
        }
        ImGui::EndDisabled();
        Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_REVERT_FIELD" ) );
        ImGui::PopID();
    }

    template<typename Property, typename DrawValue>
    void MaterialWindow::propertyField( const FieldInfo& info, Property&& property, DrawValue&& drawValue )
    {
        field( info, [&properties = Get( _material )->properties(), &property, &drawValue]
        {
            auto value = property( properties );
            const bool changed = drawValue( value );
            if ( changed )
            {
                property( properties, value );
            }
            return changed;
        } );
    }

    void MaterialWindow::drawSurface( const Material& material )
    {
        using enum MaterialSetting;

        propertyField( { ._settings = MaterialSettingBit( SHADING_MODE ) },
                       []( auto& p, const auto... value ) { return p.shadingMode( value... ); },
                       []( ShadingMode& value ) { return EnumCombo( value, ShadingModeName ); } );
        propertyField( { ._settings = MaterialSettingBit( BASE_COLOUR ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_BASE_COLOUR" ) },
                       []( auto& p, const auto&... value ) { return p.baseColour( value... ); },
                       []( FColour4& value ) { return ColourField( value._v, 4 ); } );
        if ( material.properties().shadingMode() == ShadingMode::PBR_SG )
        {
            propertyField( { ._settings = MaterialSettingBit( SPECULAR_GLOSSINESS ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_SPEC_GLOSS" ) },
                           []( auto& p, const auto&... value ) { return p.specGloss( value... ); },
                           []( Material::SpecularGlossiness& value ) { return UnitSlider( value.y ); } );
            propertyField( { ._settings = MaterialSettingBit( SPECULAR ), ._replacedBy = TextureSlot::SPECULAR },
                           []( auto& p, const auto&... value ) { return p.specular( value... ); },
                           []( FColour3& value ) { return ColourField( value._v, 3 ); } );
        }
        else
        {
            propertyField( { ._settings = MaterialSettingBit( METALLIC ), ._replacedBy = TextureSlot::METALNESS },
                           []( auto& p, const auto... value ) { return p.metallic( value... ); },
                           UnitSlider );
            propertyField( { ._settings = MaterialSettingBit( ROUGHNESS ), ._replacedBy = TextureSlot::ROUGHNESS },
                           []( auto& p, const auto... value ) { return p.roughness( value... ); },
                           UnitSlider );
        }

        const auto dielectricSpecular = []( auto& p, const auto&... value ) { return p.dielectricSpecular( value... ); };
        propertyField( { ._settings = MaterialSettingBit( SPECULAR_FACTOR ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_SPEC_FACTOR" ) },
                       dielectricSpecular,
                       []( MaterialExtensions::DielectricSpecular& value ) { return UnitSlider( value._factor ); } );
        propertyField( { ._settings = MaterialSettingBit( IOR ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_IOR" ) },
                       dielectricSpecular,
                       []( MaterialExtensions::DielectricSpecular& value )
                       {
                           const bool changed = DragField( value._ior, 0.005f, 0.f, 5.f, ImGuiSliderFlags_None ); // Typed values may be higher
                           value._ior = std::clamp( value._ior, 0.f, F32_MAX );
                           return changed;
                       } );
        propertyField( { ._settings = MaterialSettingBit( SPECULAR_TINT ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_SPEC_TINT" ) },
                       dielectricSpecular,
                       []( MaterialExtensions::DielectricSpecular& value ) { return ColourField( value._colour._v, 3 ); } );
        const char* notOcclusion = material.getTextureInfo( TextureSlot::OCCLUSION )._label != nullptr ? LOCALE_TEXT( "EDITOR_MAT_TIP_NOT_AN_OCCLUSION_MAP" ) : nullptr;
        propertyField( { ._settings = MaterialSettingBit( OCCLUSION ), ._tooltip = notOcclusion, ._replacedBy = TextureSlot::OCCLUSION },
                       []( auto& p, const auto... value ) { return p.occlusion( value... ); },
                       UnitSlider );
        propertyField( { ._settings = MaterialSettingBit( OCCLUSION_STRENGTH ), ._tooltip = notOcclusion != nullptr ? notOcclusion : LOCALE_TEXT( "EDITOR_MAT_TIP_OCCLUSION_STRENGTH" ) },
                       []( auto& p, const auto... value ) { return p.occlusionStrength( value... ); },
                       UnitSlider );

        const auto emissive = []( auto& p, const auto&... value ) { return p.emissive( value... ); };
        const FColour3 emissiveBefore = _before->properties().emissive(); // Brings back the tint or the strength when an edit passes through black
        // Without its strength, so that the picker can show the colour
        propertyField( { ._settings = MaterialSettingBit( EMISSIVE ), ._label = LOCALE_TEXT( "EDITOR_MAT_EMISSIVE_COLOUR" ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_EMISSIVE_COLOUR" ) },
                       emissive,
                       [&emissiveBefore]( FColour3& value )
                       {
                           F32 strength = Strength( value );
                           FColour3 colour = strength > 0.f ? WithEmissiveStrength( value, 1.f ) : FColour3{ 0.f };
                           if ( !ColourField( colour._v, 3 ) )
                           {
                               return false;
                           }
                           strength = strength > 0.f ? strength : Strength( emissiveBefore );
                           value = Strength( colour ) > 0.f ? WithEmissiveStrength( colour, strength > 0.f ? strength : 1.f ) : FColour3{ 0.f };
                           return true;
                       } );
        propertyField( { ._settings = MaterialSettingBit( EMISSIVE ), ._label = LOCALE_TEXT( "EDITOR_MAT_EMISSIVE_STRENGTH" ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_EMISSIVE_STRENGTH" ) },
                       emissive,
                       [&emissiveBefore]( FColour3& value )
                       {
                           F32 strength = Strength( value );
                           const bool changed = DragField( strength, 0.05f, 0.f, FLT_MAX );
                           value = changed ? WithEmissiveStrength( emissiveBefore, strength ) : value;
                           return changed;
                       } );
        propertyField( { ._settings = MaterialSettingBit( AMBIENT ) },
                       []( auto& p, const auto&... value ) { return p.ambient( value... ); },
                       []( FColour3& value ) { return ColourField( value._v, 3 ); } );
    }

    void MaterialWindow::drawImages( Material& material )
    {
        for ( U8 i = 0u; i < to_base( TextureSlot::COUNT ); ++i )
        {
            const TextureSlot slot = static_cast<TextureSlot>( i );
            const char* tooltip = slot == TextureSlot::METALNESS ? LOCALE_TEXT( "EDITOR_MAT_TIP_METALNESS_PACKED" ) : nullptr;
            field( { ._settings = MaterialSettingBit( slot ), ._label = ImageName( material, slot ), ._tooltip = tooltip }, [this, &material, slot]
            {
                if ( _scrollToImage == slot )
                {
                    ImGui::SetScrollHereY();
                }
                return drawImage( material, slot );
            } );

            if ( !_locked && !material.hasOwnShaders() )
            {
                if ( const ResourcePath file = Util::ImageFileDroppedOnRow(); !file.empty() )
                {
                    _imagePicker.load( file, { ._nodeGUID = _targetNode, ._material = _material, ._slot = slot } );
                }
            }
        }
    }

    bool MaterialWindow::drawImage( Material& material, const TextureSlot slot )
    {
        const Material::TextureInfo& info = material.getTextureInfo( slot );
        ImGui::BeginGroup();
        if ( info._ptr != INVALID_HANDLE<Texture> )
        {
            drawThumbnail( info._ptr, slot );
            ImGui::SameLine();
        }

        ImGui::BeginGroup();
        bool changed = drawImageButtons( material, slot );
        if ( info._ptr != INVALID_HANDLE<Texture> )
        {
            if ( HasOperation( material, slot ) )
            {
                TextureOperation operation = info._operation;
                ImGui::SetNextItemWidth( -FLT_MIN );
                ImGui::BeginDisabled( _locked || material.hasOwnShaders() );
                if ( EnumCombo( operation, OperationName ) )
                {
                    material.setTextureOperation( slot, operation );
                    changed = true;
                }
                ImGui::EndDisabled();
                Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_TEX_OPERATION" ) );
            }
            changed = drawPlacement( material, slot ) || changed;
        }
        ImGui::EndGroup();
        ImGui::EndGroup();
        return changed;
    }

    void MaterialWindow::drawThumbnail( const Handle<Texture> image, const TextureSlot slot )
    {
        const Texture& texture = *Get( image );
        const TextureType type = texture.descriptor()._texType;
        const bool isFlat = type == TextureType::TEXTURE_2D || type == TextureType::TEXTURE_2D_ARRAY;
        const F32 size = ImGui::GetFrameHeight() * 2.f;
        const F32 top = ImageTools::UseUpperLeftOrigin() ? 0.f : 1.f;
        const bool clicked = isFlat && texture.getState() == ResourceState::RES_LOADED
                                 ? ImGui::ImageButton( "##image", to_TexID( image ), ImVec2( size, size ), ImVec2( 0.f, top ), ImVec2( 1.f, 1.f - top ) )
                                 : ImGui::Button( LOCALE_TEXT( "EDITOR_MAT_VIEW" ) );
        if ( clicked )
        {
            _previewedImage = slot;
        }
        Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_VIEW_TEXTURE" ) );
    }

    bool MaterialWindow::drawImageButtons( Material& material, const TextureSlot slot )
    {
        const Handle<Texture> image = material.getTexture( slot );
        const bool hasImage = image != INVALID_HANDLE<Texture>;
        const bool isFixed = material.hasOwnShaders();
        bool changed = false;

        ImGui::BeginGroup();
        if ( hasImage )
        {
            const char* name = Get( image )->assetName().c_str();
            ImGui::TextUnformatted( name );
            Tooltip( name );
        }
        const MaterialImagePicker::Image target{ ._nodeGUID = _targetNode, ._material = _material, ._slot = slot };
        const Str<256> chooseLabel = ImGui::LocalisedLabel( _imagePicker.isLoading( _targetNode, slot ) ? LOCALE_TEXT( "EDITOR_MAT_LOADING_ELLIPSIS" )
                                                                                                        : LOCALE_TEXT( "EDITOR_MAT_CHOOSE_ELLIPSIS" ),
                                                            "choose" );
        ImGui::BeginDisabled( _locked || isFixed || _imagePicker.isDialogOpen() );
        if ( ImGui::Button( chooseLabel.c_str() ) )
        {
            _imagePicker.browse( context().mainWindow().getRawWindow(), target );
        }
        ImGui::EndDisabled();
        Tooltip( isFixed ? LOCALE_TEXT( "EDITOR_MAT_TIP_FIXED_IMAGES" ) : LOCALE_TEXT( "EDITOR_MAT_TIP_CHOOSE_IMAGE" ) );
        if ( hasImage )
        {
            ImGui::SameLine();
            ImGui::BeginDisabled( _locked || isFixed );
            if ( ImGui::Button( ICON_FK_TIMES "##remove" ) )
            {
                changed = material.overrideTexture( slot, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
            }
            ImGui::EndDisabled();
            Tooltip( isFixed ? LOCALE_TEXT( "EDITOR_MAT_TIP_FIXED_IMAGES" ) : LOCALE_TEXT( "EDITOR_MAT_TIP_REMOVE_IMAGE" ) );
        }
        ImGui::EndGroup();
        return changed;
    }

    bool MaterialWindow::drawPlacement( Material& material, const TextureSlot slot )
    {
        const Material::TextureInfo& info = material.getTextureInfo( slot );
        const bool isPlaced = info._uvSet != 0u || !info._uvTransform.isIdentity();
        const ImGuiTreeNodeFlags open = isPlaced ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        if ( !ImGui::TreeNodeEx( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_PLACEMENT_AND_FILTER" ), "Placement and filter" ).c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | open ) )
        {
            return false;
        }

        const char* uvSets[] = { LOCALE_TEXT( "EDITOR_MAT_UV_SET_FIRST" ), LOCALE_TEXT( "EDITOR_MAT_UV_SET_SECOND" ) };
        static_assert( std::size( uvSets ) == Material::MAX_UV_SETS );
        I32 uvSet = info._uvSet;
        UVTransform transform = info._uvTransform;
        F32 degrees = RotationDegrees( transform );
        ImGui::BeginDisabled( _locked || material.hasOwnShaders() );
        ImGui::SetNextItemWidth( -FLT_MIN );
        bool changed = Util::Combo( "##uvSet", &uvSet, uvSets, to_I32( std::size( uvSets ) ) );
        Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_UV_SET" ) );
        changed = DragRow( LOCALE_TEXT( "EDITOR_MAT_UV_OFFSET" ), { transform._offset._v, 2u }, 0.005f ) || changed;
        changed = DragRow( LOCALE_TEXT( "EDITOR_MAT_UV_SCALE" ), { transform._scale._v, 2u }, 0.01f ) || changed;
        if ( DragRow( LOCALE_TEXT( "EDITOR_MAT_UV_ROTATION" ), { &degrees, 1u }, 0.5f ) )
        {
            transform._rotation = RotationFromDegrees( degrees );
            changed = true;
        }
        const bool sampled = drawSampler( material, slot );
        ImGui::EndDisabled();
        ImGui::TreePop();
        if ( changed )
        {
            material.setTextureUVMapping( slot, to_U8( uvSet ), transform );
        }
        return changed || sampled;
    }

    bool MaterialWindow::drawSampler( Material& material, const TextureSlot slot )
    {
        SamplerDescriptor sampler = material.getTextureInfo( slot )._sampler;
        std::array<TextureWrap, 2u> edges = { sampler._wrapU, sampler._wrapV };
        const bool edgesChanged = FieldRow( LOCALE_TEXT( "EDITOR_MAT_SAMPLER_EDGES" ), std::span{ edges }, []( TextureWrap& value )
        {
            const bool changed = EnumCombo( value, WrapName );
            Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_SAMPLER_EDGES" ) );
            return changed;
        } );
        const bool filterChanged = FieldRow( LOCALE_TEXT( "EDITOR_MAT_SAMPLER_FILTER" ), std::span{ &sampler._magFilter, 1u }, []( TextureFilter& value )
        {
            const bool changed = EnumCombo( value, FilterName );
            Tooltip( LOCALE_TEXT( "EDITOR_MAT_TIP_SAMPLER_FILTER" ) );
            return changed;
        } );
        if ( filterChanged )
        {
            const bool isPixelated = sampler._magFilter == TextureFilter::NEAREST;
            sampler._minFilter       = isPixelated ? sampler._minFilter : TextureFilter::LINEAR;
            sampler._anisotropyLevel = isPixelated ? U8{ 0u } : SamplerDescriptor{}._anisotropyLevel;
        }
        if ( edgesChanged || filterChanged )
        {
            sampler._wrapU = edges[0];
            sampler._wrapV = edges[1];
            material.setSampler( slot, sampler );
        }
        return edgesChanged || filterChanged;
    }

    void MaterialWindow::drawTransparencyAndRelief()
    {
        using enum MaterialSetting;

        field( { ._settings = MaterialSettingBit( ALPHA_TEST ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_ALPHA_TEST" ) },
               [&properties = Get( _material )->properties()]
        {
            const char* names[] =
            {
                LOCALE_TEXT( "EDITOR_COMMON_OFF" ),
                LOCALE_TEXT( "EDITOR_COMMON_ON" ),
                LOCALE_TEXT( "EDITOR_MAT_ALPHA_DECIDED_BY_TEXTURES" )
            };
            const Material::Properties::Overrides& overrides = properties.overrides();
            const I32 current = overrides.alphaTested() ? 1 : 0;
            I32 choice = overrides.alphaModeFromContent() ? 2 : current;
            if ( !Util::Combo( "##value", &choice, names, to_I32( std::size( names ) ) ) )
            {
                return false;
            }
            if ( choice == 2 )
            {
                properties.alphaModeFromContent( true );
            }
            else
            {
                properties.alphaTested( choice == 1 );
            }
            return true;
        } );
        propertyField( { ._settings = MaterialSettingBit( ALPHA_CUTOFF ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_ALPHA_CUTOFF" ) },
                       []( auto& p, const auto... value ) { return p.alphaCutoff( value... ); },
                       UnitSlider );
        field( { ._settings = MaterialSettingBit( IGNORE_ALBEDO_ALPHA ) }, [&properties = Get( _material )->properties()]
        {
            bool ignored = properties.overrides().ignoreTexDiffuseAlpha();
            const bool changed = Toggle( ignored );
            properties.ignoreTexDiffuseAlpha( ignored );
            return changed;
        } );
        propertyField( { ._settings = MaterialSettingBit( TRANSMISSION ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_TRANSMISSION" ) },
                       []( auto& p, const auto... value ) { return p.transmission( value... ); },
                       UnitSlider );
        propertyField( { ._settings = MaterialSettingBit( DOUBLE_SIDED ) },
                       []( auto& p, const auto... value ) { return p.doubleSided( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( BUMP_METHOD ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_BUMP_METHOD" ) },
                       []( auto& p, const auto... value ) { return p.bumpMethod( value... ); },
                       BumpMethodCombo );
        if ( const Material& material = *Get( _material );
             material.properties().bumpMethod() == BumpMethod::PARALLAX_OCCLUSION && material.getTexture( TextureSlot::HEIGHTMAP ) == INVALID_HANDLE<Texture> )
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex( 1 );
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_MAT_NO_HEIGHT_TEXTURE" ) );
        }
        propertyField( { ._settings = MaterialSettingBit( NORMAL_SCALE ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_NORMAL_SCALE" ) },
                       []( auto& p, const auto... value ) { return p.normalScale( value... ); },
                       []( F32& value ) { return DragField( value, 0.01f, -FLT_MAX, FLT_MAX ); } );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_FACTOR ) },
                       []( auto& p, const auto... value ) { return p.parallaxFactor( value... ); },
                       []( F32& value ) { return Util::SliderFloat( "##value", &value, 0.f, 0.2f, "%.3f", ImGuiSliderFlags_AlwaysClamp ); } );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_SELF_SHADOW ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_PARALLAX_SHADOWS" ) },
                       []( auto& p, const auto... value ) { return p.parallaxSelfShadow( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_DEPTH_OFFSET ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_PARALLAX_DEPTH_OFFSET" ) },
                       []( auto& p, const auto... value ) { return p.parallaxDepthOffset( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_CLIP_UV ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_PARALLAX_CLIP_UV" ) },
                       []( auto& p, const auto... value ) { return p.parallaxClipUV( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_CURVATURE ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_PARALLAX_CURVATURE" ) },
                       []( auto& p, const auto... value ) { return p.parallaxCurvature( value... ); },
                       Toggle );
    }

    void MaterialWindow::drawRendering()
    {
        using enum MaterialSetting;

        propertyField( { ._settings = MaterialSettingBit( RECEIVES_SHADOWS ) },
                       []( auto& p, const auto... value ) { return p.receivesShadows( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( SPECULAR_ANTI_ALIASING ),
                         ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_SPECULAR_AA" ) },
                       []( auto& p, const auto... value ) { return p.specularAntiAliasing( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( DECAL_LAYERS ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_DECAL_LAYERS" ) },
                       []( auto& p, const auto... value ) { return p.decalLayerMask( value... ); },
                       []( U8& value )
        {
            U32 mask = value;
            bool changed = false;
            for ( I32 layer = 0; layer < 8; ++layer )
            {
                if ( layer % 4 != 0 )
                {
                    ImGui::SameLine();
                }
                ImGui::PushID( layer );
                changed = ImGui::CheckboxFlags( "##layer", &mask, 1u << layer ) || changed;
                if ( ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled ) )
                {
                    ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_MAT_LAYER_N" ), layer );
                }
                ImGui::PopID();
            }
            value = to_U8( mask );
            return changed;
        } );
        propertyField( { ._settings = MaterialSettingBit( REFLECTOR_TYPE ) },
                       []( auto& p, const auto... value ) { return p.reflectorType( value... ); },
                       []( ReflectorType& value ) { return EnumCombo( value, TypeUtil::ReflectorTypeToString ); } );
        propertyField( { ._settings = MaterialSettingBit( ROUGH_REFLECTIONS ), ._tooltip = LOCALE_TEXT( "EDITOR_MAT_TIP_ROUGH_REFLECTIONS" ) },
                       []( auto& p, const auto... value ) { return p.roughReflections( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( REFRACTOR_TYPE ) },
                       []( auto& p, const auto... value ) { return p.refractorType( value... ); },
                       []( RefractorType& value ) { return EnumCombo( value, TypeUtil::RefractorTypeToString ); } );
    }

    void MaterialWindow::drawShaderProgram( Material& material )
    {
        if ( BeginFields( "##pass" ) )
        {
            const auto passField = []( const char* label, const auto& drawValue )
            {
                ImGui::PushID( label );
                DrawLabel( label, nullptr, false );
                ImGui::SetNextItemWidth( -FLT_MIN );
                drawValue();
                ImGui::PopID();
            };
            passField( LOCALE_TEXT( "EDITOR_MAT_STAGE" ), [this]
            {
                auto ret = EnumCombo( _stagePass._stage, TypeUtil::RenderStageToString );
                DIVIDE_UNUSED( ret );
            } );
            passField( LOCALE_TEXT( "EDITOR_MAT_PASS" ), [this]
            {
                auto ret = EnumCombo( _stagePass._passType, TypeUtil::RenderPassTypeToString );
                DIVIDE_UNUSED( ret );
            } );
            passField( LOCALE_TEXT( "EDITOR_MAT_VARIANT" ), [this]
            {
                constexpr U8 MIN = 0u;
                constexpr U8 MAX = to_base( RenderStagePass::VariantType::COUNT ) - 1u;
                Util::SliderScalar( "##value",                      //label
                                    ImGuiDataType_U8,               //dataType
                                    &_stagePass._variant,           //data
                                    &MIN,                           //min
                                    &MAX,                           //max
                                    nullptr,                        //format
                                    ImGuiSliderFlags_AlwaysClamp ); //flags
            } );
            ImGui::EndTable();
        }

        const Handle<ShaderProgram> handle = material.computeAndGetProgramHandle( _stagePass );
        ImGui::Text( LOCALE_TEXT( "EDITOR_MAT_SKINNING" ), TypeUtil::SkinningModeToString( material.properties().skinningMode() ) );
        if ( handle == INVALID_HANDLE<ShaderProgram> )
        {
            ImGui::Text( LOCALE_TEXT( "EDITOR_MAT_PROGRAM" ), material.shaderPending( _stagePass ) ? LOCALE_TEXT( "EDITOR_MAT_LOADING" ) : LOCALE_TEXT( "EDITOR_MAT_FAILED_LOWER" ) );
            return;
        }

        ShaderProgram& program = *Get( handle );
        if ( !ImGui::TreeNodeEx( "##program", ImGuiTreeNodeFlags_SpanAvailWidth, LOCALE_TEXT( "EDITOR_MAT_PROGRAM" ), program.resourceName().c_str() ) )
        {
            return;
        }

        const auto showStatus = [this]( const char* message, const bool error )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _parent, message, Time::SecondsToMilliseconds<F32>( 3 ), error );
        };
        const auto listDefines = []( const char* title, const ModuleDefines& defines )
        {
            ImGui::TextDisabled( "%s", title );
            for ( const auto& [text, appendPrefix] : defines )
            {
                ImGui::BulletText( "%s", text.c_str() );
            }
        };

        const ShaderProgramDescriptor& descriptor = program.descriptor();
        constexpr U64 SHADER_TYPE_KEYS[] =
        {
            _ID( "EDITOR_MAT_SHADER_FRAGMENT" ), _ID( "EDITOR_MAT_SHADER_VERTEX" ),
            _ID( "EDITOR_MAT_SHADER_GEOMETRY" ), _ID( "EDITOR_MAT_SHADER_TESC" ),
            _ID( "EDITOR_MAT_SHADER_TESE" ), _ID( "EDITOR_MAT_SHADER_COMPUTE" ),
            _ID( "EDITOR_MAT_SHADER_MESH" ), _ID( "EDITOR_MAT_SHADER_TASK" )
        };
        static_assert( std::size( SHADER_TYPE_KEYS ) == to_base( ShaderType::COUNT ) );
        for ( const ShaderModuleDescriptor& module : descriptor._modules )
        {
            ImGui::PushID( &module );
            const char* variant = module._variant.empty() ? "" : module._variant.c_str();
            if ( ImGui::TreeNodeEx( "##module", ImGuiTreeNodeFlags_SpanAvailWidth, "%s: %s %s", Locale::Get( SHADER_TYPE_KEYS[to_base( module._moduleType )], false ), module._sourceFile.c_str(), variant ) )
            {
                if ( ImGui::Button( LOCALE_TEXT( "EDITOR_MAT_OPEN_SOURCE_FILE" ) ) )
                {
                    const ResourcePath& textEditor = Attorney::EditorGeneralWidget::externalTextEditorPath( _parent );
                    if ( openFile( textEditor.string(), Paths::Shaders::GLSL::g_GLSLShaderLoc, module._sourceFile.c_str() ) != FileError::NONE )
                    {
                        showStatus( LOCALE_TEXT( "EDITOR_MAT_STATUS_OPEN_SOURCE_FAILED" ), true );
                    }
                }
                listDefines( LOCALE_TEXT( "EDITOR_MAT_DEFINES" ), module._defines );
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if ( !descriptor._globalDefines.empty() )
        {
            listDefines( LOCALE_TEXT( "EDITOR_MAT_GLOBAL_DEFINES" ), descriptor._globalDefines );
        }
        if ( ImGui::Button( LOCALE_TEXT( "EDITOR_MAT_REBUILD_FROM_SOURCE" ) ) )
        {
            bool skipped = false;
            const bool rebuilt = program.recompile( skipped );
            showStatus( !rebuilt ? LOCALE_TEXT( "EDITOR_MAT_STATUS_REBUILD_FAILED" ) : skipped ? LOCALE_TEXT( "EDITOR_MAT_STATUS_SHADER_UP_TO_DATE" ) : LOCALE_TEXT( "EDITOR_MAT_STATUS_SHADER_REBUILT" ), !rebuilt );
        }
        ImGui::TreePop();
    }

    template<typename Value, typename DrawValue>
    void MaterialWindow::renderStateField( const char* label, Value RenderStateBlock::* member, DrawValue&& drawValue, const char* const fieldLock )
    {
        Material& material = *Get( _material );
        const bool followsMainPass = _stagePass._passType == RenderPassType::PRE_PASS && material.hasAlphaTestedDepthPass( _stagePass._stage );
        const char* const lockReason = followsMainPass ? LOCALE_TEXT( "EDITOR_MAT_LOCK_CUTOUT_DEPTH" ) : fieldLock;
        ImGui::PushID( label );
        DrawLabel( label, lockReason, false );
        RenderStateBlock block = material.getOrCreateRenderStateBlock( _stagePass );
        const Value before = block.*member;
        ImGui::BeginGroup();
        ImGui::SetNextItemWidth( -FLT_MIN );
        ImGui::BeginDisabled( _locked || lockReason != nullptr );
        const bool changed = drawValue( block.*member );
        ImGui::EndDisabled();
        ImGui::EndGroup();
        Tooltip( lockReason );
        const bool held = ImGui::IsItemActive();
        const auto undoSetter = RenderStateUndoSetter( &material, _stagePass, member );
        if ( changed )
        {
            material.setRenderStateBlock( block, _stagePass._stage, _stagePass._passType, _stagePass._variant );
        }
        trackEdit( changed, held, false, [this, labelStr = string{ label }, member, before, undoSetter]
        {
            return [this, labelStr, member, before, undoSetter, pass = _stagePass]
            {
                UndoEntry<Value> undo{};
                undo._name = labelStr;
                undo._oldVal = before;
                undo._newVal = Get( _material )->getOrCreateRenderStateBlock( pass ).*member;
                undo._ownerGUID = _ownerGUID;
                undo._dataSetter = undoSetter;
                _parent.registerUndoEntry( undo );
            };
        } );
        ImGui::PopID();
    }

    void MaterialWindow::drawRenderStates()
    {
        const auto mask = []( U32& value )
        {
            return Util::InputScalar( "##value", ImGuiDataType_U32, &value, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal );
        };
        const auto compare = []( ComparisonFunction& value )
        {
            return EnumCombo( value, TypeUtil::ComparisonFunctionToString );
        };
        const auto stencil = []( StencilOperation& value )
        {
            return EnumCombo( value, TypeUtil::StencilOperationToString );
        };

        // See RenderPassExecutor::ConfigureOITCoverageMark
        const char* const stencilLock = _stagePass._passType == RenderPassType::OIT_PASS ? LOCALE_TEXT( "EDITOR_MAT_LOCK_OIT_STENCIL" ) : nullptr;
        // See Material::matchAlphaTestedDepthPass
        const bool depthReady = _stagePass._passType == RenderPassType::MAIN_PASS && Get( _material )->hasAlphaTestedDepthPass( _stagePass._stage );
        const char* const depthLock = depthReady ? LOCALE_TEXT( "EDITOR_MAT_LOCK_DEPTH_PASS" ) : nullptr;

        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_CULL_MODE" ), &RenderStateBlock::_cullMode, []( CullMode& value )
        {
            return EnumCombo( value, TypeUtil::CullModeToString );
        } );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_FILL_MODE" ), &RenderStateBlock::_fillMode, []( FillMode& value )
        {
            return EnumCombo( value, TypeUtil::FillModeToString );
        } );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_CCW_FRONT" ), &RenderStateBlock::_frontFaceCCW, Toggle );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_WRITTEN_CHANNELS" ), &RenderStateBlock::_colourWrite, []( P32& value )
        {
            constexpr const char* CHANNELS[] = { "R", "G", "B", "A" };
            bool changed = false;
            for ( size_t i = 0u; i < std::size( CHANNELS ); ++i )
            {
                if ( i > 0u )
                {
                    ImGui::SameLine();
                }
                bool written = value.b[i] == 1u;
                if ( ImGui::Checkbox( CHANNELS[i], &written ) )
                {
                    value.b[i] = written ? 1u : 0u;
                    changed = true;
                }
            }
            return changed;
        } );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_DEPTH_TEST" ), &RenderStateBlock::_depthTestEnabled, Toggle, depthLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_DEPTH_WRITE" ), &RenderStateBlock::_depthWriteEnabled, Toggle, depthLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_DEPTH_FUNC" ), &RenderStateBlock::_zFunc, compare, depthLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_DEPTH_BIAS_SLOPE" ), &RenderStateBlock::_zBias, []( F32& value ) { return DragField( value, 0.05f, 0.f, 1000.f ); } );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_DEPTH_BIAS_UNITS" ), &RenderStateBlock::_zUnits, []( F32& value ) { return DragField( value, 0.5f, 0.f, 65536.f ); } );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_SCISSOR_TEST" ), &RenderStateBlock::_scissorTestEnabled, Toggle );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_TEST" ), &RenderStateBlock::_stencilEnabled, Toggle, stencilLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_FUNC" ), &RenderStateBlock::_stencilFunc, compare, stencilLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_REF" ), &RenderStateBlock::_stencilRef, mask, stencilLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_MASK" ), &RenderStateBlock::_stencilMask, mask, stencilLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_WRITE_MASK" ), &RenderStateBlock::_stencilWriteMask, mask, stencilLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_FAIL" ), &RenderStateBlock::_stencilFailOp, stencil, stencilLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_ZFAIL" ), &RenderStateBlock::_stencilZFailOp, stencil, stencilLock );
        renderStateField( LOCALE_TEXT( "EDITOR_MAT_RS_STENCIL_PASS" ), &RenderStateBlock::_stencilPassOp, stencil, stencilLock );
    }

    void MaterialWindow::drawImagePreview( const Material& material )
    {
        if ( _previewedImage == TextureSlot::COUNT )
        {
            return;
        }

        const Handle<Texture> image = material.getTexture( _previewedImage );
        if ( image == INVALID_HANDLE<Texture> )
        {
            _previewedImage = TextureSlot::COUNT;
            return;
        }

        const Str<256> title = Util::StringFormat<Str<256>>( LOCALE_TEXT( "EDITOR_MAT_TEXTURE_PREVIEW_PREFIX" ), Get( image )->resourceName().c_str() );
        const bool closed = Attorney::EditorGeneralWidget::modalTextureView( _parent,           //editor
                                                                             title.c_str(),     //modalName
                                                                             image,             //tex
                                                                             float2{ 512.f },   //dimensions
                                                                             true,              //preserveAspect
                                                                             false );           //useModal
        if ( closed )
        {
            _previewedImage = TextureSlot::COUNT;
        }
    }
} //namespace Divide
