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
        TerrainWidget( TerrainEditor& terrainEditor, NodeCreator& nodeCreator, TaskPool& taskPool ) noexcept;

        void openDialog( I64 parentGUID );
        /// Call once per frame, outside any menu
        void drawDialog();
        /// Call inside the property panel. folder is a name in Paths::g_heightmapLocation
        void drawProperties( const string& folder );

    private:
        struct Form
        {
            void reset( const TerrainSettings& settings );

            TerrainSettings _settings;
            ImageFields     _images;
        };

        void drawSettings( Form& form, bool hasHeights );
        void drawLayers( TerrainBlendMap& blendMap );

    private:
        TerrainEditor&       _terrainEditor;
        NodeCreator&         _nodeCreator;
        GroundMaterialWidget _newMaterial;
        Form                 _new;
        Form                 _edited;
        TerrainSettings      _saved;                ///< What the files of the edited terrain hold
        vector<string>       _folders;
        vector<string>       _materials;
        string               _newName;
        string               _editedFolder;
        const char*          _nameProblem     = nullptr;
        size_t               _selectedFolder  = 0u; ///< 0 for a new one, then one per folder
        I64                  _parentGUID      = -1;
        ImGuiID              _newMaterialFor  = 0u; ///< The channel that asked for a material
        U32                  _changeCount     = 0u;
        bool                 _dialogRequested = false;
        bool                 _editable        = false;
    };

    FWD_DECLARE_MANAGED_CLASS( TerrainWidget );
}

#endif //DVD_EDITOR_TERRAIN_WIDGET_H_
