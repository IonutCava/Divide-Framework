// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_TERRAIN_EDITOR_H_
#define DVD_EDITOR_TERRAIN_EDITOR_H_

#include "Core/Resources/Headers/Resource.h"
#include "Environment/Terrain/Headers/TerrainFolder.h"

namespace Divide
{
    class Editor;
    class NodeCreator;
    class Scene;
    class SceneGraphNode;
    class Terrain;

    /// Changes terrain folders in the background and shows the result in the scene
    class TerrainEditor final : NonCopyable, NonMovable
    {
    public:
        TerrainEditor( Editor& parent, NodeCreator& nodeCreator ) noexcept;
        ~TerrainEditor();

        /// Writes a new folder, then adds a node that uses it
        void create( const string& folder, const TerrainSettings& settings, I64 parentGUID );
        /// Writes the changed files, then reloads the terrains that use the folder. Fails if its files no longer hold the old settings
        void apply( const string& folder, const TerrainSettings& oldSettings, const TerrainSettings& settings );
        /// Copies the folder, changes the copy and lets the node use it. Fails if the files no longer hold the old settings
        void saveAs( const string& folder,
                     const string& newFolder,
                     const TerrainSettings& oldSettings,
                     const TerrainSettings& settings,
                     I64 nodeGUID );

        /// Shown to the user. nullptr if a terrain can be changed now
        [[nodiscard]] const char* blockedReason() const noexcept;
        /// Shown to the user. nullptr if no change is about to add its own undo entry or to give a node another folder
        [[nodiscard]] const char* undoBlockedReason() const noexcept;
        /// Shown to the user. nullptr unless this was the last change from a form and it failed
        [[nodiscard]] const char* failure( const string& folder, const TerrainSettings& settings ) const noexcept;
        [[nodiscard]] bool creating() const noexcept;
        /// Grows whenever files may have changed
        [[nodiscard]] U32 changeCount() const noexcept { return _changeCount; }

        [[nodiscard]] bool loading() const noexcept { return !_reloads.empty(); }
        /// True while a task writes terrain files. Nothing else may load them then
        [[nodiscard]] bool writing() const noexcept;

        /// Call at the end of the frame. Terrains only change while the simulation doesn't play
        void process();
        /// Terrains that still load are released later, by process()
        void cancel() noexcept;

    private:
        struct Failure;
        struct Files;
        struct Job;
        struct Reload
        {
            Handle<Terrain> _terrain   = INVALID_HANDLE<Terrain>;
            I64             _nodeGUID  = -1; ///< -1 once the reload is cancelled
            bool            _newFolder = false;
        };

        static void RunJob( Job& job );
        void finishJob( const Scene& scene, const Job& job );
        void reloadTerrains( const Scene& scene, const string& folder );
        void startReload( const SceneGraphNode& node, const string& folder, bool newFolder );
        /// Returns false while the reload has to wait
        [[nodiscard]] bool processReload( const Scene& scene, Reload& reload );
        void registerUndo( const Scene& scene, const std::shared_ptr<Files>& files );
        void registerFolderUndo( const Scene& scene, const string& oldFolder, const string& newFolder, I64 nodeGUID );
        void showMessage( std::string_view message, bool error ) const;

    private:
        Editor&                        _parent;
        NodeCreator&                   _nodeCreator;
        vector<std::shared_ptr<Job>>   _jobs; ///< Only the first one runs
        std::unique_ptr<const Failure> _failure;
        vector<Reload>                 _reloads;
        std::atomic_uint               _loadTasks{ 0u };
        U32                            _revision    = 0u;
        U32                            _changeCount = 0u;
    };

    FWD_DECLARE_MANAGED_CLASS( TerrainEditor );
}

#endif //DVD_EDITOR_TERRAIN_EDITOR_H_
