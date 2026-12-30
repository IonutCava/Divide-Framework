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
#include "Graphs/Headers/SceneGraph.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/DisplayWindow.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Scenes/Headers/Scene.h"
#include "Utility/Headers/ImageTools.h"

namespace Divide
{
    namespace
    {
        constexpr const char* SHADING_MODE_NAMES[] = { "Flat", "Toon", "Metallic / roughness", "Specular / glossiness", "None" };
        static_assert( std::size( SHADING_MODE_NAMES ) == to_base( ShadingMode::COUNT ) + 1u );

        constexpr const char* BUMP_METHOD_NAMES[] = { "None", "Normal map", "Legacy parallax (normal only)", "Parallax occlusion", "None" };
        static_assert( std::size( BUMP_METHOD_NAMES ) == to_base( BumpMethod::COUNT ) + 1u );

        constexpr const char* OPERATION_NAMES[] =
        {
            "Not used", "Multiply", "Add", "Subtract", "Divide", "Smooth add", "Signed add", "Decal", "Replace", "None"
        };
        static_assert( std::size( OPERATION_NAMES ) == to_base( TextureOperation::COUNT ) + 1u );
        constexpr const char* FIXED_IMAGES = "This object has its own shaders, which use the textures in their own way";

        constexpr const char* IMAGE_NAMES[] =
        {
            "Albedo", "Opacity", "Normal", "Height", "Specular", "Metallic", "Roughness", "Occlusion", "Emissive", "Second albedo"
        };
        static_assert( std::size( IMAGE_NAMES ) == to_base( TextureSlot::COUNT ) );

        constexpr const char* WRAP_NAMES[] = { "Stretch", "Border", "Repeat", "Mirror", "Mirror once" };
        static_assert( std::size( WRAP_NAMES ) == to_base( TextureWrap::COUNT ) );

        constexpr const char* FILTER_NAMES[] = { "Smooth", "Pixelated" };
        static_assert( std::size( FILTER_NAMES ) == to_base( TextureFilter::COUNT ) );

        constexpr const char* SETTING_NAMES[] =
        {
            "Shading", "Base colour", "Emissive", "Ambient", "Specular", "Glossiness",
            "Specular strength", "Refraction index", "Specular tint", "Metallic", "Roughness", "Occlusion",
            "Occlusion strength", "Normal scale", "Relief", "Parallax depth", "Parallax shadows", "Parallax depth offset", "Clip parallax at UV edges", "Clip curved silhouettes", "Transmission", "See-through",
            "Drop clear texels", "Cut out", "Cutout edge", "Ignore albedo alpha", "Albedo alpha is opacity", "Double sided",
            "Receives shadows", "Decal layers", "Steady highlights", "Reflection", "Refraction"
        };
        static_assert( std::size( SETTING_NAMES ) == to_base( MaterialSetting::COUNT ) );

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
            return label != nullptr ? label : IMAGE_NAMES[to_base( slot )];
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
            if ( !Util::BeginCombo( "##value", BUMP_METHOD_NAMES[to_base( value )] ) )
            {
                return false;
            }

            const BumpMethod previous = value;
            for ( const BumpMethod method : { BumpMethod::NONE, BumpMethod::NORMAL, BumpMethod::PARALLAX_OCCLUSION } )
            {
                if ( ImGui::Selectable( BUMP_METHOD_NAMES[to_base( method )], method == previous ) )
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
                return "cutout";
            }
            return material.hasTransparency() ? "see-through" : "opaque";
        }
    }

    MaterialWindow::MaterialWindow( Editor& parent, PlatformContext& context, const Descriptor& descriptor )
        : DockedWindow( parent, descriptor )
        , PlatformContextComponent( context )
        , _preview( parent )
        , _imagePicker( context )
    {
    }

    const char* MaterialWindow::ShadingName( const Material& material ) noexcept
    {
        return material.hasOwnShaders() ? "Own shaders" : SHADING_MODE_NAMES[to_base( material.properties().shadingMode() )];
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
            ImGui::TextWrapped( "Select an object that has a material to edit it here." );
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
            drawFields( "Surface", OPEN, [this, &material]() { drawSurface( material ); } );
            if ( _scrollToImage != TextureSlot::COUNT )
            {
                ImGui::SetNextItemOpen( true );
            }
            drawFields( "Textures", OPEN, [this, &material]() { drawImages( material ); } );
            _scrollToImage = TextureSlot::COUNT;
            drawFields( "Transparency and relief", ImGuiTreeNodeFlags_None, [this]() { drawTransparencyAndRelief(); } );
            drawFields( "Rendering", ImGuiTreeNodeFlags_None, [this]() { drawRendering(); } );
            drawGroup( "Shader program and render states", ImGuiTreeNodeFlags_None, [this, &material]()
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
        constexpr const char* REVERT = ICON_FK_UNDO " Revert all";
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 pinWidth = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize( PIN, nullptr, true ).x;
        const F32 revertWidth = ImGui::CalcTextSize( REVERT ).x + style.FramePadding.x * 2.f;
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
        Tooltip( "Keep this material here when another node is selected" );

        ImGui::SameLine();
        ImGui::BeginDisabled( _locked || _changedSinceSave == 0u );
        if ( ImGui::Button( REVERT ) )
        {
            applyLook( "Revert material", _saved, MaterialAppearance::ALL_SETTINGS, { &_targetNode, 1u } );
        }
        ImGui::EndDisabled();
        Tooltip( "Bring back the settings and textures of the last save. Render states only change back with Undo." );

        drawSharing( material );

        const I32 changes = std::popcount( _changedSinceSave );
        constexpr RenderStagePass VIEW_PASS{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const bool isBuilding = material.shaderRequested( VIEW_PASS ) && material.shaderPending( VIEW_PASS );
        const char* shaderState = isBuilding ? ", building its shader" : "";
        ImGui::TextDisabled( "%s, %s%s", ShadingName( material ), SurfaceKind( material ), shaderState );
        if ( changes > 0 )
        {
            const string text = Util::StringFormat( "{} changed since the last save", changes );
            Util::SameLineIfRoom( ImGui::CalcTextSize( text.c_str() ).x );
            ImGui::TextColored( Util::ThemeColours::Current()._accent, "%s", text.c_str() );
        }
        if ( _locked )
        {
            ImGui::TextColored( Util::ThemeColours::Current()._paused, ICON_FK_LOCK " Editing locked while playing. Pause or stop to edit." );
        }
        if ( material.ignoreXMLData() )
        {
            ImGui::TextWrapped( "This object sets up its material itself. Your changes are not saved with the scene." );
        }
        else if ( !_isSaved )
        {
            ImGui::TextWrapped( "This object is not saved with the scene, and neither are your changes." );
        }
        ImGui::Separator();
    }

    void MaterialWindow::drawSharing( Material& material )
    {
        constexpr const char* COPY = ICON_FK_FILES_O " Copy";
        constexpr const char* PASTE = ICON_FK_CLIPBOARD " Paste";
        constexpr const char* APPLY = "Apply to all...";
        constexpr const char* UNIQUE = "Unique";
        const ImGuiStyle& style = ImGui::GetStyle();
        const auto buttonWidth = [&style]( const char* label ) { return ImGui::CalcTextSize( label ).x + style.FramePadding.x * 2.f; };

        if ( ImGui::Button( COPY ) )
        {
            _copied = std::make_shared<const MaterialAppearance>( material );
        }
        Tooltip( "Copy all settings and textures of this material. Kept until the scene closes." );

        Util::SameLineIfRoom( buttonWidth( PASTE ) );
        ImGui::BeginDisabled( _locked || _copied == nullptr );
        if ( ImGui::Button( PASTE ) )
        {
            findPasteRecipients();
            const bool onlyTarget = _recipients.empty() || ( _recipients.size() == 1u && _recipients.front() == _targetNode );
            if ( onlyTarget && _leftOut == 0u && _copied->fits( material ) )
            {
                applyLook( "Paste material", _copied, MaterialAppearance::ALL_SETTINGS, { &_targetNode, 1u } );
            }
            else
            {
                ImGui::OpenPopup( "##paste" );
            }
        }
        ImGui::EndDisabled();
        Tooltip( _copied == nullptr ? "Copy a material first" : "Give the copied settings and textures to this material" );

        Util::SameLineIfRoom( buttonWidth( APPLY ) );
        ImGui::BeginDisabled( _locked );
        if ( ImGui::Button( APPLY ) )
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
        Tooltip( "Give settings of this material to the objects that started with the same one" );

        Util::SameLineIfRoom( ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize( UNIQUE ).x );
        ImGui::BeginDisabled( _locked || !_isSaved );
        bool unique = material.unique();
        if ( ImGui::Checkbox( UNIQUE, &unique ) )
        {
            UndoEntry<bool> undo{};
            undo._name = "Unique material";
            undo._oldVal = !unique;
            undo._newVal = unique;
            undo._ownerGUID = _ownerGUID;
            undo._dataSetter = [handle = _material]( const bool& value ) { Get( handle )->unique( value ); };
            _parent.registerUndoEntry( undo );
            material.unique( unique );
        }
        ImGui::EndDisabled();
        Tooltip( _isSaved                   ? "\"Apply to all\" on another object leaves this material alone. Saved with the scene."
                 : material.ignoreXMLData() ? "This object sets up its material itself, so this can't be saved with the scene"
                                            : "This object is not saved with the scene, so this can't be saved either" );

        drawPastePopup( material );
        drawApplyPopup( material );
    }

    void MaterialWindow::drawPreview( const Material& material )
    {
        if ( material.hasOwnShaders() )
        {
            ImGui::TextDisabled( "No preview: this object has its own shaders" );
            return;
        }

        const F32 fontSize = ImGui::GetFontSize();
        const F32 width = ImGui::GetContentRegionAvail().x;
        const bool beside = width >= fontSize * 46.f;
        if ( !beside && !ImGui::CollapsingHeader( "Preview", ImGuiTreeNodeFlags_DefaultOpen ) )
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
        if ( _copied->fits( material ) && ImGui::Selectable( Util::StringFormat( "Only {}###target", nodeName( _targetNode ) ).c_str() ) )
        {
            applyLook( "Paste material", _copied, MaterialAppearance::ALL_SETTINGS, { &_targetNode, 1u } );
        }
        const bool onlyTarget = _recipients.size() == 1u && _recipients.front() == _targetNode;
        const string selected = _recipients.size() == 1u ? Util::StringFormat( "Selected: {}###selected", nodeName( _recipients.front() ) )
                                                         : Util::StringFormat( "{} selected objects###selected", _recipients.size() );
        if ( !_recipients.empty() && !onlyTarget && ImGui::Selectable( selected.c_str() ) )
        {
            applyLook( "Paste material", _copied, MaterialAppearance::ALL_SETTINGS, _recipients );
        }
        ImGui::EndDisabled();
        if ( _leftOut > 0u )
        {
            ImGui::TextDisabled( "%zu of the selected objects can't take it: no material, or different shaders", _leftOut );
        }
        else if ( !_copied->fits( material ) )
        {
            ImGui::TextDisabled( "%s can't take it: one of the two has shaders of its own", nodeName( _targetNode ) );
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
            ImGui::TextUnformatted( "No other object started with this material, or the others are all unique." );
        }
        else if ( _applicable == 0u )
        {
            ImGui::TextUnformatted( "All objects that started with this material have the same settings." );
        }
        else
        {
            ImGui::TextUnformatted( "Settings that differ:" );
            const F32 rows = std::min( to_F32( std::popcount( _applicable ) ), 8.f );
            if ( ImGui::BeginChild( "##settings", ImVec2( ImGui::GetFontSize() * 18.f, ImGui::GetFrameHeightWithSpacing() * rows ) ) )
            {
                for ( U64 left = _applicable; left != 0u; left &= left - 1u )
                {
                    const I32 index = std::countr_zero( left );
                    const I32 image = index - to_I32( to_base( MaterialSetting::COUNT ) );
                    const U64 setting = U64{ 1u } << index;
                    const string label = image < 0 ? string{ SETTING_NAMES[index] } : Util::StringFormat( "{} texture", IMAGE_NAMES[image] );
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
            const string title = Util::StringFormat( "Other objects: {}###objects", _recipients.size() );
            if ( ImGui::TreeNode( title.c_str() ) )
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
        if ( ImGui::Button( "Apply" ) )
        {
            // An undo may have made one of them unique since the popup opened
            erase_if( _recipients, [owners = sharingOwners()]( const I64 nodeGUID ) { return std::ranges::find( owners, nodeGUID ) == owners.end(); } );
            applyLook( "Apply to all", std::make_shared<const MaterialAppearance>( material ), _chosen, _recipients );
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if ( ImGui::Button( "Cancel" ) )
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
                Attorney::EditorGeneralWidget::showStatusMessage( _parent, "Stop the simulation, then choose the texture again", Time::SecondsToMilliseconds<F32>( 5 ), true );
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
        _parent.registerUndoEntry( LookUndo( "Choose texture",                      //name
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
        const char* label = info._label != nullptr ? info._label : SETTING_NAMES[std::countr_zero( info._settings )];
        ImGui::PushID( label );
        DrawLabel( label, info._tooltip, changedSinceSave );
        ImGui::BeginGroup();
        ImGui::SetNextItemWidth( -FLT_MIN );
        ImGui::BeginDisabled( _locked && !isImage );
        const bool changed = !replaced && drawValue();
        ImGui::EndDisabled();
        if ( replaced && ImGui::Button( "Set by its texture", ImVec2( -FLT_MIN, 0.f ) ) )
        {
            _scrollToImage = info._replacedBy;
        }
        ImGui::EndGroup();
        const bool held = ImGui::IsItemActive();
        Tooltip( replaced ? "The texture replaces this value. Click to go to the texture." : nullptr );
        trackEdit( changed, held, IsColourPickerOpen(), [this, name = label, settings = info._settings]
        {
            return [this, name, settings]
            {
                registerLookUndo( name, settings );
            };
        } );

        ImGui::TableNextColumn();
        ImGui::BeginDisabled( _locked || !changedSinceSave );
        if ( ImGui::SmallButton( ICON_FK_UNDO ) )
        {
            applyLook( label, _saved, info._settings, { &_targetNode, 1u } );
        }
        ImGui::EndDisabled();
        Tooltip( "Back to the last saved value" );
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
                       []( ShadingMode& value ) { return EnumCombo( value, []( const ShadingMode mode ) { return SHADING_MODE_NAMES[to_base( mode )]; } ); } );
        propertyField( { ._settings = MaterialSettingBit( BASE_COLOUR ), ._tooltip = "Combined with the albedo texture" },
                       []( auto& p, const auto&... value ) { return p.baseColour( value... ); },
                       []( FColour4& value ) { return ColourField( value._v, 4 ); } );
        if ( material.properties().shadingMode() == ShadingMode::PBR_SG )
        {
            propertyField( { ._settings = MaterialSettingBit( SPECULAR_GLOSSINESS ), ._tooltip = "Multiplies the alpha of the specular texture. Roughness is 1 - glossiness." },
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
        propertyField( { ._settings = MaterialSettingBit( SPECULAR_FACTOR ), ._tooltip = "How strongly a non-metal reflects, also at grazing angles" },
                       dielectricSpecular,
                       []( MaterialExtensions::DielectricSpecular& value ) { return UnitSlider( value._factor ); } );
        propertyField( { ._settings = MaterialSettingBit( IOR ), ._tooltip = "How much a non-metal reflects when seen head on: 1.33 is water, 1.5 is glass or plastic" },
                       dielectricSpecular,
                       []( MaterialExtensions::DielectricSpecular& value )
                       {
                           const bool changed = DragField( value._ior, 0.005f, 0.f, 5.f, ImGuiSliderFlags_None ); // Typed values may be higher
                           value._ior = std::clamp( value._ior, 0.f, F32_MAX );
                           return changed;
                       } );
        propertyField( { ._settings = MaterialSettingBit( SPECULAR_TINT ), ._tooltip = "Colours the reflections of a non-metal that is seen head on" },
                       dielectricSpecular,
                       []( MaterialExtensions::DielectricSpecular& value ) { return ColourField( value._colour._v, 3 ); } );
        const char* notOcclusion = material.getTextureInfo( TextureSlot::OCCLUSION )._label != nullptr ? "The bound texture is not an occlusion map" : nullptr;
        propertyField( { ._settings = MaterialSettingBit( OCCLUSION ), ._tooltip = notOcclusion, ._replacedBy = TextureSlot::OCCLUSION },
                       []( auto& p, const auto... value ) { return p.occlusion( value... ); },
                       UnitSlider );
        propertyField( { ._settings = MaterialSettingBit( OCCLUSION_STRENGTH ), ._tooltip = notOcclusion != nullptr ? notOcclusion : "How much of the occlusion texture is applied" },
                       []( auto& p, const auto... value ) { return p.occlusionStrength( value... ); },
                       UnitSlider );

        const auto emissive = []( auto& p, const auto&... value ) { return p.emissive( value... ); };
        const FColour3 emissiveBefore = _before->properties().emissive(); // Brings back the tint or the strength when an edit passes through black
        // Without its strength, so that the picker can show the colour
        propertyField( { ._settings = MaterialSettingBit( EMISSIVE ), ._label = "Emissive colour", ._tooltip = "Multiplies the emissive texture" },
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
        propertyField( { ._settings = MaterialSettingBit( EMISSIVE ), ._label = "Emissive strength", ._tooltip = "The brightest channel of the emitted light" },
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
            const char* tooltip = slot == TextureSlot::METALNESS ? "Without a roughness texture, a colour texture holds both: roughness in green, metallic in blue" : nullptr;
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
                if ( EnumCombo( operation, []( const TextureOperation value ) { return OPERATION_NAMES[to_base( value )]; } ) )
                {
                    material.setTextureOperation( slot, operation );
                    changed = true;
                }
                ImGui::EndDisabled();
                Tooltip( "How the texture is combined with the colour" );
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
                                 : ImGui::Button( "View" );
        if ( clicked )
        {
            _previewedImage = slot;
        }
        Tooltip( "Click to look at the texture" );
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
        const char* label = _imagePicker.isLoading( _targetNode, slot ) ? "Loading...###choose" : "Choose...###choose";
        ImGui::BeginDisabled( _locked || isFixed || _imagePicker.isDialogOpen() );
        if ( ImGui::Button( label ) )
        {
            _imagePicker.browse( context().mainWindow().getRawWindow(), target );
        }
        ImGui::EndDisabled();
        Tooltip( isFixed ? FIXED_IMAGES : "Choose an image file, or drag one here from the Content Explorer" );
        if ( hasImage )
        {
            ImGui::SameLine();
            ImGui::BeginDisabled( _locked || isFixed );
            if ( ImGui::Button( ICON_FK_TIMES "##remove" ) )
            {
                changed = material.overrideTexture( slot, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
            }
            ImGui::EndDisabled();
            Tooltip( isFixed ? FIXED_IMAGES : "Use no texture" );
        }
        ImGui::EndGroup();
        return changed;
    }

    bool MaterialWindow::drawPlacement( Material& material, const TextureSlot slot )
    {
        const Material::TextureInfo& info = material.getTextureInfo( slot );
        const bool isPlaced = info._uvSet != 0u || !info._uvTransform.isIdentity();
        const ImGuiTreeNodeFlags open = isPlaced ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        if ( !ImGui::TreeNodeEx( "Placement and filter", ImGuiTreeNodeFlags_SpanAvailWidth | open ) )
        {
            return false;
        }

        constexpr const char* UV_SETS[] = { "First UV set", "Second UV set" };
        static_assert( std::size( UV_SETS ) == Material::MAX_UV_SETS );
        I32 uvSet = info._uvSet;
        UVTransform transform = info._uvTransform;
        F32 degrees = RotationDegrees( transform );
        ImGui::BeginDisabled( _locked || material.hasOwnShaders() );
        ImGui::SetNextItemWidth( -FLT_MIN );
        bool changed = Util::Combo( "##uvSet", &uvSet, UV_SETS, to_I32( std::size( UV_SETS ) ) );
        Tooltip( "The coordinates of the model that place the texture. A model without a second set uses the first." );
        changed = DragRow( "Offset", { transform._offset._v, 2u }, 0.005f ) || changed;
        changed = DragRow( "Scale", { transform._scale._v, 2u }, 0.01f ) || changed;
        if ( DragRow( "Rotation", { &degrees, 1u }, 0.5f ) )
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
        const bool edgesChanged = FieldRow( "Edges", std::span{ edges }, []( TextureWrap& value )
        {
            const bool changed = EnumCombo( value, []( const TextureWrap wrap ) { return WRAP_NAMES[to_base( wrap )]; } );
            Tooltip( "What follows beyond the edges of the texture: left and right, then top and bottom" );
            return changed;
        } );
        const bool filterChanged = FieldRow( "Filter", std::span{ &sampler._magFilter, 1u }, []( TextureFilter& value )
        {
            const bool changed = EnumCombo( value, []( const TextureFilter filter ) { return FILTER_NAMES[to_base( filter )]; } );
            Tooltip( "Pixelated keeps every texel sharp up close. Smooth blends them, near and far." );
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

        field( { ._settings = MaterialSettingBit( ALPHA_TEST ), ._tooltip = "Draws texels as either solid or gone. Use it for leaves and other masks." },
               [&properties = Get( _material )->properties()]
        {
            constexpr const char* NAMES[] = { "Off", "On", "Decided by the textures" };
            const Material::Properties::Overrides& overrides = properties.overrides();
            const I32 current = overrides.alphaTested() ? 1 : 0;
            I32 choice = overrides.alphaModeFromContent() ? 2 : current;
            if ( !Util::Combo( "##value", &choice, NAMES, to_I32( std::size( NAMES ) ) ) )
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
        propertyField( { ._settings = MaterialSettingBit( ALPHA_CUTOFF ), ._tooltip = "A cut out surface drops the texels with an alpha below this" },
                       []( auto& p, const auto... value ) { return p.alphaCutoff( value... ); },
                       UnitSlider );
        field( { ._settings = MaterialSettingBit( IGNORE_ALBEDO_ALPHA ) }, [&properties = Get( _material )->properties()]
        {
            bool ignored = properties.overrides().ignoreTexDiffuseAlpha();
            const bool changed = Toggle( ignored );
            properties.ignoreTexDiffuseAlpha( ignored );
            return changed;
        } );
        propertyField( { ._settings = MaterialSettingBit( TRANSMISSION ), ._tooltip = "Share of the light that passes through, tinted by the base colour" },
                       []( auto& p, const auto... value ) { return p.transmission( value... ); },
                       UnitSlider );
        propertyField( { ._settings = MaterialSettingBit( DOUBLE_SIDED ) },
                       []( auto& p, const auto... value ) { return p.doubleSided( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( BUMP_METHOD ), ._tooltip = "Needs a normal texture. Parallax occlusion also needs a height texture." },
                       []( auto& p, const auto... value ) { return p.bumpMethod( value... ); },
                       BumpMethodCombo );
        if ( const Material& material = *Get( _material );
             material.properties().bumpMethod() == BumpMethod::PARALLAX_OCCLUSION && material.getTexture( TextureSlot::HEIGHTMAP ) == INVALID_HANDLE<Texture> )
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex( 1 );
            ImGui::TextDisabled( "No height texture, so parallax is off" );
        }
        propertyField( { ._settings = MaterialSettingBit( NORMAL_SCALE ), ._tooltip = "Strength of the normal texture. Negative values turn bumps into dents." },
                       []( auto& p, const auto... value ) { return p.normalScale( value... ); },
                       []( F32& value ) { return DragField( value, 0.01f, -FLT_MAX, FLT_MAX ); } );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_FACTOR ) },
                       []( auto& p, const auto... value ) { return p.parallaxFactor( value... ); },
                       []( F32& value ) { return Util::SliderFloat( "##value", &value, 0.f, 0.2f, "%.3f", ImGuiSliderFlags_AlwaysClamp ); } );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_SELF_SHADOW ), ._tooltip = "Raised parts of the relief cast shadows from directional lights" },
                       []( auto& p, const auto... value ) { return p.parallaxSelfShadow( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_DEPTH_OFFSET ), ._tooltip = "The relief writes its own depth, so other objects meet it at its true surface. Leaves this material out of screen-space effects." },
                       []( auto& p, const auto... value ) { return p.parallaxDepthOffset( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_CLIP_UV ), ._tooltip = "Cuts away relief that leaves the height texture. Leaves this material out of screen-space effects." },
                       []( auto& p, const auto... value ) { return p.parallaxClipUV( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( PARALLAX_CURVATURE ), ._tooltip = "Cuts away relief beyond the outline of a curved surface. Leaves this material out of screen-space effects." },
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
                         ._tooltip = "Softens highlights where the surface curves quickly, so that thin or distant shiny parts do not flicker. Also softens mirrors." },
                       []( auto& p, const auto... value ) { return p.specularAntiAliasing( value... ); },
                       Toggle );
        propertyField( { ._settings = MaterialSettingBit( DECAL_LAYERS ), ._tooltip = "Takes the decals of the ticked layers" },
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
                    ImGui::SetTooltip( "Layer %d", layer );
                }
                ImGui::PopID();
            }
            value = to_U8( mask );
            return changed;
        } );
        propertyField( { ._settings = MaterialSettingBit( REFLECTOR_TYPE ) },
                       []( auto& p, const auto... value ) { return p.reflectorType( value... ); },
                       []( ReflectorType& value ) { return EnumCombo( value, TypeUtil::ReflectorTypeToString ); } );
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
            passField( "Stage", [this]
            {
                auto ret = EnumCombo( _stagePass._stage, TypeUtil::RenderStageToString );
                DIVIDE_UNUSED( ret );
            } );
            passField( "Pass", [this]
            {
                auto ret = EnumCombo( _stagePass._passType, TypeUtil::RenderPassTypeToString );
                DIVIDE_UNUSED( ret );
            } );
            passField( "Variant", [this]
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
        ImGui::Text( "Skinning: %s", TypeUtil::SkinningModeToString( material.properties().skinningMode() ) );
        if ( handle == INVALID_HANDLE<ShaderProgram> )
        {
            ImGui::Text( "Program: %s", material.shaderPending( _stagePass ) ? "loading..." : "failed" );
            return;
        }

        ShaderProgram& program = *Get( handle );
        if ( !ImGui::TreeNodeEx( "##program", ImGuiTreeNodeFlags_SpanAvailWidth, "Program: %s", program.resourceName().c_str() ) )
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
        constexpr const char* TYPE_NAMES[] = { "Fragment", "Vertex", "Geometry", "Tessellation control", "Tessellation evaluation", "Compute", "Mesh", "Task" };
        static_assert( std::size( TYPE_NAMES ) == to_base( ShaderType::COUNT ) );
        for ( const ShaderModuleDescriptor& module : descriptor._modules )
        {
            ImGui::PushID( &module );
            const char* variant = module._variant.empty() ? "" : module._variant.c_str();
            if ( ImGui::TreeNodeEx( "##module", ImGuiTreeNodeFlags_SpanAvailWidth, "%s: %s %s", TYPE_NAMES[to_base( module._moduleType )], module._sourceFile.c_str(), variant ) )
            {
                if ( ImGui::Button( "Open source file" ) )
                {
                    const ResourcePath& textEditor = Attorney::EditorGeneralWidget::externalTextEditorPath( _parent );
                    if ( openFile( textEditor.string(), Paths::Shaders::GLSL::g_GLSLShaderLoc, module._sourceFile.c_str() ) != FileError::NONE )
                    {
                        showStatus( "Couldn't open the source file.", true );
                    }
                }
                listDefines( "Defines", module._defines );
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if ( !descriptor._globalDefines.empty() )
        {
            listDefines( "Global defines", descriptor._globalDefines );
        }
        if ( ImGui::Button( "Rebuild from source" ) )
        {
            bool skipped = false;
            const bool rebuilt = program.recompile( skipped );
            showStatus( !rebuilt ? "Couldn't rebuild the shader. See Application Output." : skipped ? "The shader is up to date." : "Shader rebuilt.", !rebuilt );
        }
        ImGui::TreePop();
    }

    template<typename Value, typename DrawValue>
    void MaterialWindow::renderStateField( const char* label, Value RenderStateBlock::* member, DrawValue&& drawValue, const char* const fieldLock )
    {
        Material& material = *Get( _material );
        const bool followsMainPass = _stagePass._passType == RenderPassType::PRE_PASS && material.hasAlphaTestedDepthPass( _stagePass._stage );
        const char* const lockReason = followsMainPass ? "The depth pass of a cutout takes its states from the main pass" : fieldLock;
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
        trackEdit( changed, held, false, [this, label, member, before, undoSetter]
        {
            return [this, label, member, before, undoSetter, pass = _stagePass]
            {
                UndoEntry<Value> undo{};
                undo._name = label;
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
        const char* const stencilLock = _stagePass._passType == RenderPassType::OIT_PASS ? "The renderer sets the stencil itself in this pass" : nullptr;
        // See Material::matchAlphaTestedDepthPass
        const bool depthReady = _stagePass._passType == RenderPassType::MAIN_PASS && Get( _material )->hasAlphaTestedDepthPass( _stagePass._stage );
        const char* const depthLock = depthReady ? "A cutout's depth is already set by its depth pass" : nullptr;

        renderStateField( "Cull mode", &RenderStateBlock::_cullMode, []( CullMode& value )
        {
            return EnumCombo( value, TypeUtil::CullModeToString );
        } );
        renderStateField( "Fill mode", &RenderStateBlock::_fillMode, []( FillMode& value )
        {
            return EnumCombo( value, TypeUtil::FillModeToString );
        } );
        renderStateField( "Counterclockwise front", &RenderStateBlock::_frontFaceCCW, Toggle );
        renderStateField( "Written channels", &RenderStateBlock::_colourWrite, []( P32& value )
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
        renderStateField( "Depth test", &RenderStateBlock::_depthTestEnabled, Toggle, depthLock );
        renderStateField( "Depth write", &RenderStateBlock::_depthWriteEnabled, Toggle, depthLock );
        renderStateField( "Depth function", &RenderStateBlock::_zFunc, compare, depthLock );
        renderStateField( "Depth bias slope", &RenderStateBlock::_zBias, []( F32& value ) { return DragField( value, 0.05f, 0.f, 1000.f ); } );
        renderStateField( "Depth bias units", &RenderStateBlock::_zUnits, []( F32& value ) { return DragField( value, 0.5f, 0.f, 65536.f ); } );
        renderStateField( "Scissor test", &RenderStateBlock::_scissorTestEnabled, Toggle );
        renderStateField( "Stencil test", &RenderStateBlock::_stencilEnabled, Toggle, stencilLock );
        renderStateField( "Stencil function", &RenderStateBlock::_stencilFunc, compare, stencilLock );
        renderStateField( "Stencil reference", &RenderStateBlock::_stencilRef, mask, stencilLock );
        renderStateField( "Stencil mask", &RenderStateBlock::_stencilMask, mask, stencilLock );
        renderStateField( "Stencil write mask", &RenderStateBlock::_stencilWriteMask, mask, stencilLock );
        renderStateField( "Stencil fail", &RenderStateBlock::_stencilFailOp, stencil, stencilLock );
        renderStateField( "Stencil depth fail", &RenderStateBlock::_stencilZFailOp, stencil, stencilLock );
        renderStateField( "Stencil pass", &RenderStateBlock::_stencilPassOp, stencil, stencilLock );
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

        Str<256> title = "Texture Preview: ";
        title.append( Get( image )->resourceName().c_str() );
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
