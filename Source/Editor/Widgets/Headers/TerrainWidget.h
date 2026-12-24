// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_TERRAIN_WIDGET_H_
#define DVD_EDITOR_TERRAIN_WIDGET_H_

#include "Environment/Terrain/Headers/TerrainFolder.h"

#include <ImGuiMisc/imguifilesystem/imguifilesystem.h>

namespace Divide
{
    class NodeCreator;
    class TerrainEditor;

    /// The dialog that adds a terrain, and the same settings in the property panel
    class TerrainWidget final : NonCopyable, NonMovable
    {
    public:
        TerrainWidget( TerrainEditor& terrainEditor, NodeCreator& nodeCreator ) noexcept;

        void openDialog( I64 parentGUID );
        /// Call once per frame, outside any menu
        void drawDialog();
        /// Call inside the property panel. folder is a name in Paths::g_heightmapLocation
        void drawProperties( const string& folder );

    private:
        struct Form
        {
            void reset( const TerrainSettings& settings );

            TerrainSettings                _settings;
            string                         _pickFolder;     ///< The last folder an image came from
            std::optional<ImGuiFs::Dialog> _imagePicker;    ///< Only while the user picks an image
            size_t                         _pickedFor = 0u; ///< 0 for the heightmap, then one per blend map
        };

        void drawSettings( Form& form, bool hasHeights ) const;
        void drawLayers( TerrainBlendMap& blendMap ) const;

    private:
        TerrainEditor&  _terrainEditor;
        NodeCreator&    _nodeCreator;
        Form            _new;
        Form            _edited;
        TerrainSettings _saved;                ///< What the files of the edited terrain hold
        vector<string>  _folders;
        vector<string>  _materials;
        string          _newName;
        string          _editedFolder;
        const char*     _nameProblem     = nullptr;
        size_t          _selectedFolder  = 0u; ///< 0 for a new one, then one per folder
        I64             _parentGUID      = -1;
        U32             _changeCount     = 0u;
        bool            _dialogRequested = false;
        bool            _editable        = false;
    };

    FWD_DECLARE_MANAGED_CLASS( TerrainWidget );
}

#endif //DVD_EDITOR_TERRAIN_WIDGET_H_
