// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_ADD_NODE_MENU_H_
#define DVD_EDITOR_ADD_NODE_MENU_H_

#include "Editor/Headers/NodeCatalogue.h"

#include <imgui.h>

namespace Divide
{
    class NodeCreator;
    class SceneGraphNode;
    class TerrainWidget;

    /// The add button, the hierarchy's context menu and the Object menu all draw these entries
    class AddNodeMenu final : NonCopyable, NonMovable
    {
    public:
        AddNodeMenu( NodeCreator& creator, TerrainWidget& terrainWidget ) noexcept;

        /// Call inside an open menu or popup. Without a parent, nodes go to the selected node or the root
        void drawEntries( const SceneGraphNode* parent = nullptr );
        /// Call once per frame, outside any menu
        void drawModelPicker();

    private:
        void drawGroup( NodeKindGroup group, const NodeAddContext& context, I64 parentGUID );
        void drawEntry( NodeKind kind, const NodeAddContext& context, I64 parentGUID );
        void openModelPicker( I64 parentGUID );
        void filterModels();

    private:
        NodeCreator& _creator;
        TerrainWidget& _terrainWidget;
        ImGuiTextFilter _modelFilter;
        vector<string> _models; ///< Relative to Paths::g_modelsLocation
        vector<U32> _shownModels;
        size_t _selectedModel = 0u; ///< Index in _shownModels
        I64 _modelParentGUID = -1;
        bool _modelPickerRequested = false;
    };

    FWD_DECLARE_MANAGED_CLASS( AddNodeMenu );
}

#endif //DVD_EDITOR_ADD_NODE_MENU_H_
