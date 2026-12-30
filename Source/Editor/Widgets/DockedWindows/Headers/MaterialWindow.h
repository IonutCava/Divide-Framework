// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_MATERIAL_WINDOW_H_
#define DVD_EDITOR_MATERIAL_WINDOW_H_

#include "Core/Headers/PlatformContextComponent.h"
#include "Editor/Widgets/Headers/DockedWindow.h"
#include "Editor/Widgets/Headers/MaterialImagePicker.h"
#include "Editor/Widgets/Headers/MaterialPreview.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Material/Headers/MaterialAppearance.h"

namespace Divide
{
    class RenderingComponent;
    class Scene;

    /// Edits the material of one scene node
    class MaterialWindow final : public DockedWindow, public PlatformContextComponent
    {
    public:
        using Look = std::shared_ptr<const MaterialAppearance>;

        struct SavedLook
        {
            Look _look;
            I64 _ownerGUID{ -1 }; ///< The rendering component
            I64 _nodeGUID{ -1 };
            Handle<Material> _material{ INVALID_HANDLE<Material> };
        };

        MaterialWindow( Editor& parent, PlatformContext& context, const Descriptor& descriptor );

        /// The shading mode as the window shows it
        [[nodiscard]] static const char* ShadingName( const Material& material ) noexcept;

        /// Gives the chosen images that finished loading to their materials
        void update();
        void onRemoveComponent( const EditorComponent& comp ) override;
        /// Lets go of the copied material, whose images may only live as long as the scene
        void onUnloadScene();

        [[nodiscard]] MaterialPreview& preview() noexcept { return _preview; }

        /// Shows the material of the node and brings the window to the front
        void editMaterial( I64 nodeGUID );

        /// Call before a save, and give the result to onSceneSaved once the files are written
        [[nodiscard]] vector<SavedLook> looksToSave() const;
        void onSceneSaved( const vector<SavedLook>& looks );
        /// The look at the last save. Keeps the current one if there is none yet, so call it before a change
        Look savedLook( const RenderingComponent& owner );

        /// Call before undo and redo, to register an edit that still goes on. False if its control is held and would write its value again
        [[nodiscard]] bool readyForHistory();

    protected:
        void drawInternal() override;
        void backgroundUpdateInternal() override;

    private:
        /// A change that still goes on, such as a slider drag. It gets one undo entry when it ends
        struct PendingEdit
        {
            DELEGATE_STD<void> _registerUndo;
            U32 _field{ 0u };
            bool _drawn{ false };
            bool _held{ false }; ///< By the mouse, or typed into
        };

        struct FieldInfo
        {
            U64 _settings;
            const char* _label{ nullptr }; ///< The name of the setting if there is none
            const char* _tooltip{ nullptr };
            TextureSlot _replacedBy{ TextureSlot::COUNT }; ///< The shader doesn't read the value while this image is there
        };

        [[nodiscard]] Scene& activeScene() const;
        [[nodiscard]] RenderingComponent* materialOwner( I64 nodeGUID ) const;
        [[nodiscard]] const char* nodeName( I64 nodeGUID ) const;
        [[nodiscard]] vector<I64> selectedOwners() const;
        /// Fills _recipients with the selected nodes that can take the copied material
        void findPasteRecipients();
        /// The other objects in the scene that started with the same material and may change together
        [[nodiscard]] vector<I64> sharingOwners() const;
        void updateTarget();
        void showMaterial( RenderingComponent* owner );

        void drawHeader( Material& material );
        void drawSharing( Material& material );
        void drawPastePopup( const Material& material );
        /// Beside the fields if there is room, or else above them
        void drawPreview( const Material& material );
        void drawApplyPopup( const Material& material );
        void drawSurface( const Material& material );
        void drawImages( Material& material );
        [[nodiscard]] bool drawImage( Material& material, TextureSlot slot );
        void drawThumbnail( Handle<Texture> image, TextureSlot slot );
        [[nodiscard]] bool drawImageButtons( Material& material, TextureSlot slot );
        [[nodiscard]] bool drawPlacement( Material& material, TextureSlot slot );
        [[nodiscard]] bool drawSampler( Material& material, TextureSlot slot );
        void drawTransparencyAndRelief();
        void drawRendering();
        void drawShaderProgram( Material& material );
        void drawRenderStates();
        void drawImagePreview( const Material& material );

        /// One row: the name, the value and back to the last save. drawValue returns true if it changed the value
        template<typename DrawValue>
        void field( const FieldInfo& info, DrawValue&& drawValue );
        /// property reads a setting from the properties, or writes one if it also gets a value
        template<typename Property, typename DrawValue>
        void propertyField( const FieldInfo& info, Property&& property, DrawValue&& drawValue );
        template<typename Value, typename DrawValue>
        void renderStateField( const char* label, Value RenderStateBlock::* member, DrawValue&& drawValue, const char* fieldLock = nullptr );

        /// Call right after the value of a field is drawn
        void trackEdit( bool changed, bool held, bool pickerOpen, const auto& makeRegisterUndo );
        void finishPendingEdit();
        void rememberState();
        void registerLookUndo( const char* name, U64 settings );
        /// One undo step for all nodes together
        void applyLook( const char* name, const Look& look, U64 settings, std::span<const I64> nodeGUIDs );
        void useImage( const MaterialImagePicker::Image& image );

    private:
        MaterialPreview _preview;
        vector<SavedLook> _savedLooks;
        vector<I64> _selection;
        vector<I64> _targets; ///< The nodes with materials in the selection
        vector<I64> _recipients; ///< The nodes that the open popup is about
        PendingEdit _pendingEdit;
        MaterialImagePicker _imagePicker;
        Look _before; ///< The material before the pending edit
        Look _saved;
        Look _copied;
        I64 _targetNode{ -1 };
        I64 _ownerGUID{ -1 }; ///< The rendering component of the target, which owns the undo entries
        U64 _changedSinceSave{ 0u };
        U64 _applicable{ 0u }; ///< The settings in which a recipient differs
        U64 _chosen{ 0u };
        size_t _leftOut{ 0u }; ///< The selected nodes that can't take the copied material
        D64 _lastSearch{ 0.0 }; ///< When _targets were last looked up
        Handle<Material> _material{ INVALID_HANDLE<Material> };
        RenderStagePass _stagePass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        TextureSlot _previewedImage{ TextureSlot::COUNT };
        TextureSlot _scrollToImage{ TextureSlot::COUNT };
        bool _pinned{ false };
        bool _targetsOutdated{ false }; ///< The selection changed since they were looked up
        bool _locked{ false }; ///< While the game runs
        bool _isSaved{ false }; ///< With the scene
    };
} //namespace Divide

#endif //DVD_EDITOR_MATERIAL_WINDOW_H_
