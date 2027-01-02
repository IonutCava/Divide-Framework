/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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

#pragma once
#ifndef DVD_SCENE_GRAPH_H_
#define DVD_SCENE_GRAPH_H_

#include "SceneNode.h"
#include "SceneNodeRemovalQueue.h"
#include "SceneGraphCollisionBroadphase.h"
#include "IntersectionRecord.h"
#include "Scenes/Headers/SceneComponent.h"
#include "Core/Headers/FrameListener.h"
#include "Rendering/Lighting/Headers/MovedShadowCasters.h"

namespace ECS {
    class ECSEngine;
};

namespace Divide {
class SceneState;
class SceneGraphNode;
namespace XML
{
    struct SaveSnapshot;
    struct SceneNode;
    struct WrittenNode;
}

struct Ray;
struct SGNRayResult;
class PhysicsRayQueryScratch;
class RigidBodyComponent;

namespace Attorney
{
    class SceneGraphSGN;
    class SceneGraphBoundsComponent;
    class SceneGraphRigidBodyComponent;
    class SceneGraphTestAccess;
};

struct SceneGraphNodeDescriptor;

FWD_DECLARE_MANAGED_CLASS(ECSManager);

/// Per-window node event work counters, read by the smoke harness through the [PerfMetrics] sceneGraph log line.
/// Worker threads add with relaxed atomics; the main thread reads and resets once per window.
struct SceneGraphUpdateStats
{
    std::atomic<U32> _eventNodes{ 0u };
    std::atomic<U32> _shaderReadyEvents{ 0u };
    /// Spatial-change requests raised by node events, before they are coalesced to one call per node per drain
    std::atomic<U32> _spatialRequests{ 0u };
    std::atomic<U32> _spatialProcessed{ 0u };
    std::atomic<U32> _collisionWalks{ 0u };
    std::atomic<U32> _collisionNodesVisited{ 0u };
};

class SceneGraph final : NonCopyable,
                         public FrameListener,
                         public SceneComponent
{

    friend class Attorney::SceneGraphSGN;
    friend class Attorney::SceneGraphBoundsComponent;
    friend class Attorney::SceneGraphRigidBodyComponent;
    friend class Attorney::SceneGraphTestAccess;

   public:
    explicit SceneGraph(Scene& parentScene);
    ~SceneGraph() override;

    void load();
    void unload();

    const SceneGraphNode* getRoot() const noexcept { return _root; }
    SceneGraphNode* getRoot() noexcept { return _root; }

    SceneGraphNode* findNode(const Str<128>& name, bool sceneNodeName = false) const;
    SceneGraphNode* findNode(U64 nameHash, bool sceneNodeName = false) const;
    SceneGraphNode* findNode(I64 guid) const;
    /// Constant-time lookup of a live node; returns nullptr once the node is destroyed
    [[nodiscard]] SceneGraphNode* findNodeByGUID(I64 guid) const;
    /// Also finds a node that gameplay removed: Stop brings it back
    [[nodiscard]] SceneGraphNode* findAuthoredNode(I64 guid) const;
    /// All nodes, with those that gameplay removed
    [[nodiscard]] vector<const SceneGraphNode*> authoredNodes() const;

    /// Update all nodes. Called from "updateSceneState" from class Scene
    void sceneUpdate(U64 deltaTimeUS, SceneState& sceneState);

    void invalidateStaticGeometryBounds() noexcept;
    void invalidateStaticGeometryBounds(const SceneGraphNode& node) noexcept;
    /// For a node whose usage context just changed: invalidates once if it was or is now static geometry.
    void invalidateStaticGeometryBounds(const SceneGraphNode& node, bool previouslyStatic) noexcept;
    void invalidateShadowBounds(const SceneGraphNode& node, const BoundingSphere& previous, bool previousStatic,
                                bool previouslyCastShadows = false);
    void updateStaticGeometryBounds();
    [[nodiscard]] bool staticGeometryBounds(BoundingBox& boundsOut) const noexcept;
    /// Refreshes world AO if it draws the node, and the cached static shadows if the node is or was a static caster
    void invalidateWorldAO(const SceneGraphNode& node, bool previouslyStatic = false,
                           bool previouslyCastShadows = false) noexcept;
    void invalidateWorldAO() noexcept { _worldAORevision.fetch_add(1u, std::memory_order_relaxed); }
    [[nodiscard]] U64 worldAORevision() const noexcept { return _worldAORevision.load(std::memory_order_relaxed); }
    /// Refreshes the cached static shadows if the node is or was a static caster
    void invalidateStaticShadows(const SceneGraphNode& node, bool previouslyStatic = false,
                                 bool previouslyCastShadows = false) noexcept;
    [[nodiscard]] U64 staticShadowRevision() const noexcept { return _staticShadowRevision.load(std::memory_order_relaxed); }
    /// Changes whenever a node is destroyed or gains or loses a component, so callers that cache node or
    /// component pointers know to revalidate them
    [[nodiscard]] U64 structureRevision() const noexcept { return _structureRevision.load(std::memory_order_acquire); }
    void invalidateStructure() noexcept { _structureRevision.fetch_add(1u, std::memory_order_release); }

    /// Scratch is caller-owned temporary physics query storage, reused across calls.
    bool intersect(const SGNIntersectionParams& params, vector<SGNRayResult>& intersectionsOut, PhysicsRayQueryScratch& scratch) const;

    SceneGraphNode* createSceneGraphNode(PlatformContext& context, SceneGraph* sceneGraph, const SceneGraphNodeDescriptor& descriptor);

    /// Creates an unregistered subtree for an already loaded resource. Release it with destroySceneGraphNode.
    [[nodiscard]] SceneGraphNode* createDetachedNode( SceneGraphNodeDescriptor& descriptorInOut );

    void destroySceneGraphNode(SceneGraphNode*& node);
    void addToDeleteQueue(I64 guid);

    // If this function returns true, the node was successfully removed (or queued for removal)
    bool removeNode( I64 guid, bool permanent = false );
    void restoreSimulationNodes();
    bool removeNode(SceneGraphNode* node);
    // If this function returns true, nodes of the specified type were successfully removed (or queued for removal)
    bool removeNodesByType(SceneNodeType nodeType);

    const vector<SceneGraphNode*>& getNodesByType(SceneNodeType type) const;

    void getNodesByType(std::initializer_list<SceneNodeType> types, vector<SceneGraphNode*>& nodesOut) const
    {
        nodesOut.clear();
        for (const SceneNodeType type : types)
        {
            const vector<SceneGraphNode*>& nodes = getNodesByType(type);
            nodesOut.insert(cend(nodesOut), cbegin(nodes), cend(nodes));
        }
    }

    void setNodeDrawsViews(SceneGraphNode* node, NodeViews views);
    /// The order decides who gets a render target: as listed, but mirrors last.
    /// Leaves out hidden nodes and those the simulation removed
    void getNodesDrawingViews(vector<SceneGraphNode*>& nodesOut) const;

    size_t getTotalNodeCount() const noexcept;

    void onNetworkSend(U32 frameCount);

    void postLoad();

    bool saveNodeToXML(const SceneGraphNode* node);
    [[nodiscard]] NodeLoadResult loadNodeFromXML( const ResourcePath& assetsFile,
                                                  SceneGraphNode*     node,
                                                  bool&               transformLoadedOut );

    // Adds the hierarchy file and every node's file to snapshotOut.
    // A later save of any kind reads the result of the write, so let the write end first.
    void saveToXML( const ResourcePath& sceneLocation, const ResourcePath& assetsFile, XML::SaveSnapshot& snapshotOut );
    void loadFromXML( const ResourcePath& assetsFile);
    /// The node and everything below it as the scene's files would hold them. The scene must save the node
    [[nodiscard]] static XML::SceneNode CaptureNode( const SceneGraphNode& node );

    ECSManager& GetECSManager() { return *_ecsManager; }
    const ECSManager& GetECSManager() const { return *_ecsManager; }

    ECS::EntityManager* GetEntityManager();
    ECS::EntityManager* GetEntityManager() const;
    ECS::ComponentManager* GetComponentManager();
    ECS::ComponentManager* GetComponentManager() const;

    bool saveCache(ByteBuffer& outputBuffer);
    bool loadCache(ByteBuffer& inputBuffer);
    [[nodiscard]] bool dropSavedTransformEdits(ByteBuffer& bufferInOut) const;

    ECS::ECSEngine& GetECSEngine() noexcept { return _ecsEngine; }
    const ECS::ECSEngine& GetECSEngine() const noexcept { return _ecsEngine; }

    [[nodiscard]] SceneGraphUpdateStats& updateStats() noexcept { return _updateStats; }
    [[nodiscard]] bool measuringUpdateStats() const noexcept { return _measureUpdateStats; }

    /// One game tick of physics: sync existing bodies, then step and write back unless paused (gameTickUS 0).
    /// Runs before the ECS update so write-back resolves into transforms and bounds within the same tick.
    void tickPhysics(U64 gameTickUS);

    /// This will return a bounding sphere even for nodes that don't have a BoundsComponent by
    /// doing some rough estimations based on the TransformComponent (which all nodes do have)
    [[nodiscard]] static BoundingSphere GetBounds( const SceneGraphNode* sgn );

   protected:
    void onNodeMoved(const SceneGraphNode& node);
    void processRemovals();
    void restoreChildren( SceneGraphNode& parent );
    void setSubtreeRemoved( SceneGraphNode& node, bool removed );
    /// The node still has its components
    void onNodeDestroy(SceneGraphNode* oldNode);
    /// The components are gone. Runs last, because anything before it can still queue an event for the node.
    void onNodeDestroyed(SceneGraphNode* oldNode);
    void onNodeAdd(SceneGraphNode* newNode, bool reparented = false);
    void onNodeUpdated(const SceneGraphNode& node);
    /// A shader finished compiling: probes, world AO and shadow maps may need to redraw the node. Nothing moved, so no collision or spatial work.
    void onNodeShaderReady(const SceneGraphNode& node);
    /// An animated node shows another pose. Its bounds hold every pose, so only what draws its shape again has to know.
    /// poseInterpolates, here and below: the change moves the rendered pose on every frame until the next simulation tick
    void onNodePosed(const SceneGraphNode& node, bool poseInterpolates);
    void onNodeSpatialChange(const SceneGraphNode& node, bool poseInterpolates = false);

    bool frameStarted(const FrameEvent& evt) override;
    bool frameEnded(const FrameEvent& evt) override;

    void checkCollisions(BoundsComponent* bComp);
    [[nodiscard]] U32 updateCollisions(const SceneGraphNode& node, BoundsComponent& boundsA);
    void updateCollisionRegistration(const SceneGraphNode& node);
    void unregisterCollisionNode(I64 guid);
    void unregisterCollisionSubtree(const SceneGraphNode& node);
    void updateCollisionUsageContext(I64 guid, bool isStatic);
    void updateCollisionListener(I64 guid, bool hasListener);

    static void HandleIntersection( const IntersectionRecord& intersection );

   private:
    ECS::ECSEngine _ecsEngine;
    ECSManager_uptr _ecsManager;
    std::atomic_bool _nodeListChanged{ false };
    bool _unloading = false;
    std::atomic<U64> _staticGeometryRevision{ 1u };
    std::atomic<U64> _worldAORevision{ 1u };
    std::atomic<U64> _staticShadowRevision{ 1u };
    std::atomic<U64> _structureRevision{ 0u };
    U64 _computedStaticGeometryRevision = 0u;
    BoundingBox _staticGeometryBounds{};
    bool _hasStaticGeometryBounds = false;

    SceneGraphNode* _root = nullptr;
    vector<SceneGraphNode*> _nodeList;
    SceneGraphCollisionBroadphase<BoundsComponent> _collisionBroadphase;
    Mutex _intersectionsLock;
    IntersectionContainer _intersectionsCache;
    std::array<vector<SceneGraphNode*>, to_base(SceneNodeType::COUNT)> _nodesByType;
    hashMap<I64, SceneGraphNode*> _nodesByGUID;
    vector<SceneGraphNode*> _nodesDrawingViews; ///< Guarded by _nodesByTypeLock
    vector<SceneGraphNode*> _mirrorNodes;       ///< Guarded by _nodesByTypeLock

    mutable Mutex _nodeCreateMutex;
    mutable SharedMutex _nodesByTypeLock;
    SceneNodeRemovalQueue _pendingDeletion;

    mutable RecursiveMutex _nodeEventLifetimeLock;
    mutable Mutex _nodeEventLock;
    fixed_vector<SceneGraphNode*, 1024, true> _nodeEventQueue;
    fixed_vector<SceneGraphNode*, 1024, true> _processingNodeEvents;
    /// Filled by the workers that drain node events, then handed to the light pool
    MovedShadowCasters _movedShadowCasters;
    bool _processingNodeEventsActive = false;
    /// Set once per update before the event drain; workers only read it
    bool _measureUpdateStats = false;

    SceneGraphUpdateStats _updateStats;
    U64 _statsEventQueueUS = 0u;
    U64 _statsEventQueueMaxUS = 0u;
    U32 _statsUpdates = 0u;
    U32 _statsPresents = 0u;

    void logUpdateStats();

    /// Tells every node whether its file from the last saveToXML snapshot was written
    void finishSceneFileWrite();
    /// See XML::SaveSnapshot::_writtenNodes. Null if no write is left to finish
    std::shared_ptr<const vector<XML::WrittenNode>> _writtenNodes;

    mutable Mutex _nodeParentChangeLock;
    fixed_vector<SceneGraphNode*, 256, true> _nodeParentChangeQueue;
};

FWD_DECLARE_MANAGED_CLASS(SceneGraph);

namespace Attorney
{

class SceneGraphSGN
{
    static void onNodeAdd(Divide::SceneGraph* sceneGraph, SceneGraphNode* newNode, const bool reparented)
    {
        sceneGraph->onNodeAdd(newNode, reparented);
    }

    static void onNodeDestroyed(Divide::SceneGraph* sceneGraph, SceneGraphNode* oldNode)
    {
        sceneGraph->onNodeDestroyed(oldNode);
    }

    static void onNodeMoved(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node)
    {
        sceneGraph->onNodeMoved(node);
    }

    static void onNodeShaderReady(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node)
    {
        sceneGraph->onNodeShaderReady(node);
    }

    static void onNodePosed(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node, const bool poseInterpolates)
    {
        sceneGraph->onNodePosed(node, poseInterpolates);
    }

    static void onNodeSpatialChange(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node, const bool poseInterpolates = false)
    {
        sceneGraph->onNodeSpatialChange(node, poseInterpolates);
    }

    /// Call it once per drain request, so that a node is queued at most once and never needs a search
    static void onNodeEvent(Divide::SceneGraph* sceneGraph, SceneGraphNode* node)
    {
        LockGuard<Mutex> w_lock(sceneGraph->_nodeEventLock);
        sceneGraph->_nodeEventQueue.push_back(node);
    }
    
    static void onNodeParentChange(Divide::SceneGraph* sceneGraph, SceneGraphNode* node)
    {
        LockGuard<Mutex> w_lock(sceneGraph->_nodeParentChangeLock);
        insert_unique(sceneGraph->_nodeParentChangeQueue, node);
    }

    static void onNodeCollisionStateChanged(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node)
    {
        sceneGraph->updateCollisionRegistration(node);
    }

    static void onNodeCollisionRemoved(Divide::SceneGraph* sceneGraph, const I64 guid)
    {
        sceneGraph->unregisterCollisionNode(guid);
    }

    static void onNodeCollisionSubtreeRemoved(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node)
    {
        sceneGraph->unregisterCollisionSubtree(node);
    }

    static void onNodeCollisionUsageChanged(Divide::SceneGraph* sceneGraph, const I64 guid, const bool isStatic)
    {
        sceneGraph->updateCollisionUsageContext(guid, isStatic);
    }

    friend class Divide::SceneGraphNode;
};

class SceneGraphBoundsComponent
{
    static void onNodeCollisionStateChanged(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node)
    {
        sceneGraph->updateCollisionRegistration(node);
    }

    static void onNodeCollisionSubtreeRemoved(Divide::SceneGraph* sceneGraph, const SceneGraphNode& node)
    {
        sceneGraph->unregisterCollisionSubtree(node);
    }

    friend class Divide::BoundsComponent;
};

class SceneGraphRigidBodyComponent
{
    static void onNodeCollisionRemoved(Divide::SceneGraph* sceneGraph, const I64 guid)
    {
        sceneGraph->unregisterCollisionNode(guid);
    }

    static void onNodeCollisionListenerChanged(Divide::SceneGraph* sceneGraph, const I64 guid, const bool hasListener)
    {
        sceneGraph->updateCollisionListener(guid, hasListener);
    }

    friend class Divide::RigidBodyComponent;
};

};  // namespace Attorney

};  // namespace Divide

#endif //DVD_SCENE_GRAPH_H_
