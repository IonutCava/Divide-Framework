// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_TERRAIN_EDITOR_H_
#define DVD_EDITOR_TERRAIN_EDITOR_H_

#include "Core/Resources/Headers/ResourcePreload.h"
#include "Environment/Terrain/Headers/TerrainFolder.h"

namespace Divide
{
    class Editor;
    class NodeCreator;
    class Scene;
    class Terrain;

    /// Changes terrain folders in the background and shows the result in the scene
    class TerrainEditor final : NonCopyable, NonMovable
    {
    public:
        TerrainEditor( Editor& parent, NodeCreator& nodeCreator ) noexcept;
        ~TerrainEditor();

        /// Writes a new folder, then adds a node that uses it
        void create( const string& folder, const TerrainSettings& settings, I64 parentGUID );
        /// Writes the changed files, then reloads the terrains that use the folder
        void apply( const string& folder, const TerrainSettings& settings );

        /// Shown to the user. nullptr if a terrain can be changed now
        [[nodiscard]] const char* blockedReason() const noexcept;
        /// Shown to the user. nullptr if no change is about to add its own undo entry
        [[nodiscard]] const char* undoBlockedReason() const noexcept;
        /// Grows whenever files may have changed
        [[nodiscard]] U32 changeCount() const noexcept { return _changeCount; }

        /// Call at the end of the frame, never while the simulation plays
        void process();
        void reset();

    private:
        struct Files;
        struct Job;
        struct Reload
        {
            ResourcePreload<Terrain> _terrain;
            I64                      _nodeGUID = -1;
        };

        static void RunJob( Job& job );
        void finishJob( const Scene& scene, const Job& job );
        void reloadTerrains( const Scene& scene, const string& folder );
        /// Returns false while the reload has to wait
        [[nodiscard]] bool processReload( const Scene& scene, Reload& reload );
        void registerUndo( const Scene& scene, const std::shared_ptr<Files>& files );
        void showMessage( std::string_view message, bool error ) const;

    private:
        Editor&                      _parent;
        NodeCreator&                 _nodeCreator;
        vector<std::shared_ptr<Job>> _jobs; ///< Only the first one runs
        vector<Reload>               _reloads;
        U32                          _revision    = 0u;
        U32                          _changeCount = 0u;
    };

    FWD_DECLARE_MANAGED_CLASS( TerrainEditor );
}

#endif //DVD_EDITOR_TERRAIN_EDITOR_H_
