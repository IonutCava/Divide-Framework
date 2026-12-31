// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_TERRAIN_WIDGET_H_
#define DVD_EDITOR_TERRAIN_WIDGET_H_

#include "GroundMaterialWidget.h"
#include "ImageField.h"
#include "Environment/Terrain/Headers/TerrainFolder.h"

namespace Divide
{
    class NodeCreator;
    class TerrainEditor;

    /// The dialog that adds a terrain, and the same settings in the property panel
    class TerrainWidget final : NonCopyable, NonMovable
    {
    public:
        TerrainWidget( PlatformContext& context, TerrainEditor& terrainEditor, NodeCreator& nodeCreator ) noexcept;

        void openDialog( I64 parentGUID );
        /// Call once per frame, outside any menu
        void drawDialog();
        /// Call inside the property panel. folder is a name in Paths::g_heightmapLocation
        void drawProperties( const string& folder, I64 nodeGUID );
        /// True while the property panel makes a ground material, which ends when another node is selected
        [[nodiscard]] bool needsSelection() const noexcept { return _needsSelection; }

    private:
        struct Form
        {
            void reset( const TerrainSettings& settings );

            TerrainSettings                          _settings;
            ImageFields                              _images;
            std::optional<std::pair<size_t, size_t>> _newMaterialFor; ///< The blend map and channel that asked for one
        };

        struct FolderName
        {
            /// Starts with a free name
            void reset( std::string_view base );
            void draw();

            string      _text;
            const char* _problem = nullptr;
        };

        void drawSaveAs( const string& folder, I64 nodeGUID );
        void drawSettings( Form& form, bool hasHeights );
        void drawLayers( Form& form, size_t blendMapIndex );

    private:
        TerrainEditor&       _terrainEditor;
        NodeCreator&         _nodeCreator;
        GroundMaterialWidget _newMaterial;
        Form                 _new;
        Form                 _edited;
        TerrainSettings      _saved;                ///< What the files of the edited terrain hold
        vector<string>       _folders;
        vector<string>       _materials;
        FolderName           _newName;
        FolderName           _copyName;
        string               _editedFolder;
        size_t               _selectedFolder  = 0u; ///< 0 for a new one, then one per folder
        I64                  _parentGUID      = -1;
        U32                  _changeCount     = 0u;
        bool                 _dialogRequested = false;
        bool                 _editable        = false;
        bool                 _isCreating      = false;
        bool                 _isApplying      = false;
        bool                 _isTall          = false; ///< The dialog has room for the settings of a new terrain
        bool                 _panelIsBusy     = false; ///< The property panel makes a ground material in this frame
        bool                 _needsSelection  = false;
    };

    FWD_DECLARE_MANAGED_CLASS( TerrainWidget );
}

#endif //DVD_EDITOR_TERRAIN_WIDGET_H_
