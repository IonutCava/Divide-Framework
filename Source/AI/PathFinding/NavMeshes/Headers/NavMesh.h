/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

//
// Copyright (c) 2009-2010 Mikko Mononen memon@inside.org
//
// This software is provided 'as-is', without any express or implied
// warranty.  In no event will the authors be held liable for any damages
// arising from the use of this software.
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it
// freely, subject to the following restrictions:
// 1. The origin of this software must not be misrepresented; you must not
//    claim that you wrote the original software. If you use this software
//    in a product, an acknowledgment in the product documentation would be
//    appreciated but is not required.
// 2. Altered source versions must be plainly marked as such, and must not be
//    misrepresented as being the original software.
// 3. This notice may not be removed or altered from any source distribution.
//
// Changes, Additions and Refactoring : Copyright (c) 2010-2011 Lethal Concept,
// LLC
// Changes, Additions and Refactoring Author: Simon Wittenberg (MD)
// The above license is fully inherited.
//
// T3D 1.1 NavMesh class and supporting methods.
// Daniel Buckmaster, 2011
// With huge thanks to:
//    Lethal Concept http://www.lethalconcept.com/
//    Mikko Mononen http://code.google.com/p/recastnavigation/
//

#pragma once
#ifndef DVD_NAVIGATION_MESH_H_
#define DVD_NAVIGATION_MESH_H_

#include "Core/Headers/PlatformContextComponent.h"
#include "NavMeshConfig.h"
#include "NavMeshLoader.h"
#include "NavMeshContext.h"
#include "AI/PathFinding/NavMeshes/DetourTileCache/Headers/DivideTileCache.h"

namespace Divide {

namespace GFX {
    class CommandBuffer;
}

class PlatformContext;

FWD_DECLARE_MANAGED_CLASS(SceneGraphNode);

namespace AI {
namespace Navigation {

constexpr I32 NAVMESHSET_MAGIC =
    'M' << 24 | 'S' << 16 | 'E' << 8 | 'T';  //'MSET';
/// Version 5: tiled grid meshes backed by a DivideTileCache sidecar.
constexpr I32 NAVMESHSET_VERSION = 5;

struct NavMeshSetHeader {
    I32 magic;
    I32 version;
    I32 numTiles;
    F32 extents[3];
    U64 configHash;
    U64 geometryHash;
    dtNavMeshParams params;
};

struct NavMeshTileHeader {
    dtTileRef tileRef;
    I32 dataSize;
};

/// @class NavigationMesh
/// Represents a set of bounds within which a Recast navigation mesh is
/// generated.
class NavMeshDebugDraw;
class DivideDtCrowd;
class DivideRecast;
class DivideTileCache;


namespace Attorney {
    class NavigationMeshCrowd;
}

/// Immutable bundle published by NavigationMesh. Readers acquire a shared_ptr to it once per operation
/// so that replacing or unloading the navigation mesh can never free data that is still in use.
struct NavMeshSnapshot
{
    NavMeshSnapshot() = default;
    ~NavMeshSnapshot();
    NavMeshSnapshot( const NavMeshSnapshot& ) = delete;
    NavMeshSnapshot& operator=( const NavMeshSnapshot& ) = delete;

    dtNavMesh* _navMesh = nullptr;
    dtNavMeshQuery* _navQuery = nullptr;
    float3 _extents;
    U64 _configHash = 0u;
    U64 _geometryHash = 0u;
    bool _cacheValid = true;
    /// A region edit failed, so its region may hold old or missing tiles. Saving stays blocked and the next edit
    /// runs a full rebuild, which publishes a new snapshot.
    bool _needsFullRebuild = false;
    /// A tile commit failed part-way, so some tiles are missing or stale. Crowds are not attached to this snapshot.
    /// Written and read under NavigationMesh::_navigationMeshLock.
    bool _incomplete = false;
    /// Only populated when NavigationMeshConfig::getKeepInterResults() was enabled for the build
    rcContourSet* _contourSet = nullptr;
    rcPolyMesh* _polyMesh = nullptr;
    rcPolyMeshDetail* _polyMeshDetail = nullptr;
};

using NavMeshSnapshotPtr = std::shared_ptr<const NavMeshSnapshot>;

class NavigationMesh : public GUIDWrapper, public PlatformContextComponent {
    friend class Attorney::NavigationMeshCrowd;

   protected:
    enum class RenderMode : U8 {
        RENDER_NAVMESH = 0,
        RENDER_CONTOURS,
        RENDER_POLYMESH,
        RENDER_DETAILMESH,
        RENDER_PORTALS,
    };

   public:
    using CreationCallback = DELEGATE<void, NavigationMesh*, bool>;

    void setFileName(const Str<256>& fileName)
    {
        _fileName = fileName;
    }
    /// Captures a value-owned scene geometry snapshot on the calling thread, then checks caches and builds
    /// the mesh asynchronously on a worker when threaded is true.
    bool build(SceneGraphNode* sgn, CreationCallback creationCompleteCallback, bool threaded = true);
    /// Captures scene geometry under sgn on the calling thread and rebuilds only the tiles overlapping
    /// changedBounds (world space), expanded by the tile border. Blocking: call outside per-frame scene updates.
    /// The caller must keep crowds and queries from using this mesh until it returns.
    /// Falls back to a full tiled rebuild if the geometry no longer fits the tile grid.
    /// Both overloads may publish changes outside changedBounds. After an earlier edit failed, the call rebuilds the
    /// whole captured geometry instead, so it also repairs the earlier region. A failed tile commit during the call
    /// also triggers that full rebuild. Success always means the requested edit is in the published mesh.
    bool rebuildRegion(SceneGraphNode* sgn, const BoundingBox& changedBounds);
    /// Rebuilds tiles overlapping changedBounds using a scene geometry snapshot previously captured on the main thread.
    /// Safe to run on a worker without dereferencing sgn or scene-graph components.
    bool rebuildRegion(const SceneGraphNode* sgn,
                       const BoundingBox& changedBounds,
                       const NavigationMeshLoader::NavSceneSnapshot& sceneSnapshot);
    /// Asks a running build or region rebuild to stop at the next tile boundary.
    void cancelBuild() noexcept { _cancelBuild = true; }
    bool save(const SceneGraphNode* sgn);
    /// Unload the navmesh reverting the instance to an empty container
    bool unload();
    /// Render the debug mesh if debug drawing is enabled
    void draw(bool force, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
    void debugDraw(const bool state) noexcept { _debugDraw = state; }
    bool debugDraw() const noexcept { return _debugDraw; }

    void setRenderMode(const RenderMode& mode) noexcept;
    void setRenderConnections(const bool state) noexcept;

    /// Acquire the currently published navmesh/query pair. Returns nullptr if nothing is published.
    /// Hold the returned pointer for the whole operation that uses the raw Detour objects.
    [[nodiscard]] NavMeshSnapshotPtr getSnapshot() const noexcept;
    [[nodiscard]] float3 getExtents() const noexcept;
    [[nodiscard]] bool isReady() const noexcept { return getSnapshot() != nullptr; }
    /// Ready, and no failed edit left the published mesh with missing or stale tiles. Crowds attach only then.
    [[nodiscard]] bool isComplete() const noexcept;
    [[nodiscard]] bool isFullBuildInProgress() const noexcept
    {
        return _fullBuildInProgress.load(std::memory_order_acquire) ||
               _buildJobGUID.load(std::memory_order_acquire) != -1;
    }
    [[nodiscard]] bool isBuilding() const noexcept
    {
        return _building.load(std::memory_order_acquire) || isFullBuildInProgress();
    }

    bool getRandomPosition(float3& result) const;

    bool getClosestPosition(const float3& destination,
                            const float3& extents, F32 delta,
                            float3& result) const;

    bool getRandomPositionInCircle(const float3& center, F32 radius,
                                   const float3& extents, float3& result,
                                   U8 maxIters = 15) const;

    NavigationMesh(PlatformContext& context, DivideRecast& recastInterface, Scene& parentScene);
    ~NavigationMesh() override;

   private:
    enum class GenerationResult : U8
    {
        FAILED,
        CACHE_HIT,
        GENERATED
    };

    /// Initiates the build process in a separate thread.
    bool buildThreaded();
    void stopThreadedBuild();
    /// Runs the build process synchronously on the calling thread.
    bool buildProcess();
    /// Used for multithreaded loading
    void buildInternal();
    /// Captures geometry, checks caches or generates tiles, publishes the snapshot, and saves caches.
    bool executeBuild();
    /// Generates a navigation mesh or loads it from cache, staging the result.
    GenerationResult generateMesh(const NavModelData& data);
    /// Performs the Recast part of the build process.
    bool createPolyMesh(const rcConfig& cfg, const NavModelData& data, rcContextDivide* ctx);
    /// Performs the Detour part of the build process.
    bool createNavigationMesh(dtNavMeshCreateParams& params);
    /// Wraps the staged mesh in a snapshot (with query) and publishes it together with the staged hashes
    bool publishStagedMesh(NavMeshSnapshotPtr& publishedOut);
    bool rebuildRegionInternal(const BoundingBox& changedBounds,
                               const NavigationMeshLoader::NavSceneSnapshot& sceneSnapshot);
    /// Recast settings shared by every tile; bounds are filled in by the caller.
    [[nodiscard]] rcConfig makeRecastConfig() const;
    void commitSnapshot(std::shared_ptr<NavMeshSnapshot> snapshot,
                        std::unique_ptr<DivideTileCache> tileCache = {});
    void clearStagedMesh();
    bool saveSnapshot(const Str<256>& nodeName, const NavMeshSnapshot& snapshot) const;
    bool loadCache(const Str<256>& nodeName,
                   U64 configHash,
                   U64 geometryHash,
                   NavMeshPtr& navMeshOut,
                   std::unique_ptr<DivideTileCache>& tileCacheOut,
                   float3& extentsOut) const;
    bool saveCaches(const Str<256>& nodeName);
    [[nodiscard]] ResourcePath getCacheFilePath(const SceneGraphNode* sgn, const char* extension) const;
    [[nodiscard]] ResourcePath getCacheFilePath(const Str<256>& nodeName, const char* extension) const;
    bool loadConfigFromFile();
    /// Create a unique mesh name using the given root node
    static Str<256> GenerateMeshName(const SceneGraphNode* sgn);
   private:
    Scene& _parentScene;
    NavigationMeshConfig _configParams;
    bool _buildThreaded;
    bool _saveIntermediates = false;
    /// @name Intermediate data (build thread only; moved into the snapshot on publication when retained)
    /// @{
    rcHeightfield* _heightField;
    rcCompactHeightfield* _compactHeightField;
    rcContourSet* _countourSet;
    rcPolyMesh* _polyMesh;
    rcPolyMeshDetail* _polyMeshDetail;
    /// Compressed tile layers matching the published snapshot. Only touched by build / rebuild / save, one at a time.
    std::unique_ptr<DivideTileCache> _tileCache;
    /// Staged results, published together by publishStagedMesh()
    dtNavMesh* _tempNavMesh;
    std::unique_ptr<DivideTileCache> _tempTileCache;
    /// Free all stored working data.
    /// @param freeAll Force all data to be freed, retain none.
    void freeIntermediates(bool freeAll);
    /// @}
    std::atomic_bool _cancelBuild = false;

    /// Serial of the threaded build whose completion is still wanted; -1 when none or cancelled.
    std::atomic<I64> _buildJobGUID{ -1 };
    I64 _buildSerial = 0;
    /// Guards the published snapshot pointer only. Never held while using or freeing Detour objects.
    mutable Mutex _navigationMeshLock;
    std::shared_ptr<NavMeshSnapshot> _snapshot;
    /// A simple flag to say we are building (full build or region rebuild).
    std::atomic_bool _building;
    /// True across a full build() lifecycle (sync or async, until completion callback or cancellation).
    std::atomic_bool _fullBuildInProgress = false;
    /// A callback function to call after building is complete
    CreationCallback _loadCompleteClbk;
    std::atomic_bool _buildSucceeded = false;
    std::shared_ptr<U8> _callbackLifetime = std::make_shared<U8>(0u);
    Str<256> _buildNodeName;
    NavigationMeshLoader::NavSceneSnapshot _pendingSnapshot;
    /// Data file to store this nav mesh in.
    Str<256> _fileName;
    ResourcePath _filePath;
    string _configFile;
    /// Staged build results, published atomically with the mesh and query
    float3 _tempExtents;
    U64 _tempConfigHash = 0u;
    U64 _tempGeometryHash = 0u;
    /// SceneGraphNode from which to build
    SceneGraphNode* _sgn;
    std::atomic_bool _debugDraw;
    bool _renderConnections;
    RenderMode _renderMode;
    bool _lastDrawBuildingState = false;
    std::unique_ptr<NavMeshDebugDraw> _debugDrawInterface;

    Task* _buildTask = nullptr;
    DivideRecast& _recastInterface;
};

namespace Attorney {
class NavigationMeshCrowd {
    static NavMeshSnapshotPtr getSnapshot(const NavigationMesh& navMesh) noexcept {
        return navMesh.getSnapshot();
    }
    static const NavigationMeshConfig& getConfigParams(const NavigationMesh& navMesh) noexcept {
        return navMesh._configParams;
    }
    friend class Navigation::DivideDtCrowd;
};
}  // namespace Attorney
}  // namespace Navigation
}  // namespace AI
}  // namespace Divide

#endif //DVD_NAVIGATION_MESH_H_
