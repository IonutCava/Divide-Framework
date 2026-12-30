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
#ifndef DVD_RENDER_PASS_CULLER_H_
#define DVD_RENDER_PASS_CULLER_H_

#include "RenderBin.h"

#include "Core/Headers/HighWaterCapacity.h"
#include "Platform/Video/Headers/ClipPlanes.h"
#include "Platform/Video/Headers/RenderStagePass.h"
#include "Rendering/RenderPass/Headers/ViewAttachment.h"

/// This class performs all the necessary visibility checks on the scene's
/// SceneGraph to decide what get's rendered and what not
namespace Divide {

class SceneState;
class SceneRenderState;

struct Task;
class Camera;
class SceneNode;
class SceneGraph;
class SceneGraphNode;
class PlatformContext;
enum class RenderStage : U8;

enum class CullOptions : U16
{
    CULL_STATIC_NODES = toBit(1),
    CULL_DYNAMIC_NODES = toBit(2),
    CULL_AGAINST_CLIPPING_PLANES = toBit(3),
    CULL_AGAINST_FRUSTUM = toBit(4),
    CULL_AGAINST_LOD = toBit(5),
    CULL_REFLECTION_GRASS = toBit(6),
    CULL_REFLECTION_TREES = toBit(7),
    CULL_REFLECTION_DYNAMIC_OBJECTS = toBit(8),
    CULL_VEGETATION_NODES = toBit(9),
    CULL_SKINNED_NODES = toBit(10),
    CULL_TERRAIN_NODES = toBit(11),
    CULL_TRANSLUCENT_NODES = toBit(12),
    CULL_TREE_NODES = toBit(13),
    KEEP_ANY_SIZE_CASTERS = toBit(14), ///< Nodes flagged SHADOW_AT_ANY_SIZE, and containers that may hold one, pass the minimum size test
    DEFAULT_CULL_OPTIONS = CULL_AGAINST_CLIPPING_PLANES | CULL_AGAINST_FRUSTUM | CULL_AGAINST_LOD
};
DIVIDE_ENUM_FLAGS(CullOptions);

class Frustum;
struct GUIDList {
    I64* _guids = nullptr;
    size_t _count = 0u;
};

struct NodeCullParams {
    FrustumClipPlanes _clippingPlanes;
    vec4<U16> _lodThresholds = {1000u};
    float3 _minExtents = { 0.0f };
    GUIDList _ignoredGUIDS = {};
    float3 _cameraEyePos;
    float3 _rangeCameraEyePos;
    const Frustum* _frustum = nullptr;
    F32 _cullMaxDistance = F32_MAX;
    I32 _maxLoD = -1;
    RenderStagePass _stagePass{};
    PlayerIndex _viewPlayer = ViewAttachment::NO_PLAYER; // Whose own view this is: nodes attached to it draw only here
    PlayerIndex _eyePlayer = ViewAttachment::NO_PLAYER;  // Whose eye it looks from, refraction included: nodes hidden from them do not draw
};

struct VisibleNode {
    SceneGraphNode* _node = nullptr;
    F32 _distanceToCameraSq = 0.f;
    // Both are set when the main pass draw is prepared and kept for the whole view, because its draw commands depend on them
    RenderBinType _binType = RenderBinType::COUNT;
    U8 _highlightChannel = Config::Stencil::NO_HIGHLIGHT_CHANNEL;
    bool _materialReady = true;
    bool _drawPrepared = false;

    template<typename ReadinessCheck>
    [[nodiscard]] bool checkMaterialReadiness( ReadinessCheck&& check )
    {
        const bool passReady = check();
        _materialReady &= passReady;
        return passReady;
    }

    template<typename PrepareDraw>
    [[nodiscard]] bool prepareDraw( PrepareDraw&& prepare )
    {
        _drawPrepared = prepare();
        return _drawPrepared;
    }
};

/// Visible node storage that grows to the high-water mark of the nodes appended so far.
/// append() is safe from any thread. Call reserveForAppend() on one thread before a parallel fill with an upper bound on the nodes it appends,
/// so that nothing allocates while workers write. A node appended beyond the reserved capacity (the bound was wrong) is never dropped:
/// it goes to a locked spill list that settle() merges into the main storage once the appends have joined.
template<typename T = VisibleNode>
struct VisibleNodeList
{
    /// Single threaded. Makes room for `count` more appends without spilling
    void reserveForAppend(const size_t count)
    {
        const size_t needed = _index.load(std::memory_order_relaxed) + count;
        if (needed > _nodes.size())
        {
            _nodes.resize(HighWaterCapacity(_nodes.size(), needed));
        }
    }

    void append(const VisibleNodeList& other)
    {
        const size_t otherCount = other._index.load();
        DIVIDE_ASSERT(other._spill.empty() && otherCount <= other._nodes.size());

        reserveForAppend(otherCount);
        const size_t first = _index.fetch_add(otherCount);
        if (otherCount > 0u)
        {
            std::memcpy(_nodes.data() + first, other._nodes.data(), otherCount * sizeof(T));
        }
    }

    void append(const T& node)
    {
        const size_t idx = _index.fetch_add(1);
        if (idx < _nodes.size())
        {
            _nodes[idx] = node;
            return;
        }

        LockGuard<Mutex> w_lock(_spillLock);
        _spill.emplace_back(idx, node);
    }

    /// Single threaded, after every append has joined
    void settle()
    {
        if (_spill.empty())
        {
            return;
        }

        _nodes.resize(HighWaterCapacity(_nodes.size(), _index.load()));
        for (const auto& [idx, node] : _spill)
        {
            _nodes[idx] = node;
        }
        _spill.clear();
    }

    void remove(const size_t idx)
    {
        const size_t lastPos = _index.fetch_sub(1);
        DIVIDE_ASSERT(idx <= lastPos);
        _nodes[idx] = _nodes[lastPos - 1];
        _nodes[lastPos - 1] = {};
    }

    template<typename Predicate>
    void removeIf( Predicate&& predicate )
    {
        for ( size_t i = size(); i > 0u; --i )
        {
            if ( predicate( _nodes[i - 1u] ) )
            {
                remove( i - 1u );
            }
        }
    }

                  void      reset()       noexcept { _index.store(0); _spill.clear(); }
    [[nodiscard]] size_t    size()  const noexcept { return _index.load(); }
    [[nodiscard]] size_t    capacity() const noexcept { return _nodes.size(); }
    [[nodiscard]] bufferPtr data()  const noexcept { return (bufferPtr)_nodes.data(); }

    [[nodiscard]] const T& node(const size_t idx) const noexcept
    { 
        DIVIDE_ASSERT(idx < _index.load() && idx < _nodes.size());
        return _nodes[idx]; 
    }

    [[nodiscard]] T& node(const size_t idx) noexcept
    {
        DIVIDE_ASSERT(idx < _index.load() && idx < _nodes.size());
        return _nodes[idx];
    }

    VisibleNodeList& operator=(const VisibleNodeList& other)
    {
        reset();
        append(other);
        return *this;
    }

private:
    vector<T> _nodes;
    vector<std::pair<size_t, T>> _spill;
    Mutex _spillLock;
    std::atomic_size_t _index = 0;
};

struct RenderPassCuller {
    [[nodiscard]] static constexpr bool CullGeometryCategory( const U16 flags, const bool vegetation,
                                                              const bool skinned, const bool terrain,
                                                              const bool translucent = false,
                                                              const bool tree = false ) noexcept
    {
        return (vegetation && (flags & to_base(CullOptions::CULL_VEGETATION_NODES)) != 0u) ||
               (skinned && (flags & to_base(CullOptions::CULL_SKINNED_NODES)) != 0u) ||
               (terrain && (flags & to_base(CullOptions::CULL_TERRAIN_NODES)) != 0u) ||
               (translucent && (flags & to_base(CullOptions::CULL_TRANSLUCENT_NODES)) != 0u) ||
               (tree && (flags & to_base(CullOptions::CULL_TREE_NODES)) != 0u);
    }

    enum class EntityFilter : U8
    {
        PRIMITIVES = toBit( 0 ),
        MESHES = toBit( 1 ),
        TERRAIN = toBit( 2 ),
        VEGETATION = toBit( 3 ),
        WATER = toBit( 4 ),
        SKY = toBit( 5 ),
        PARTICLES = toBit( 6 ),
        COUNT = 7
    };

    [[nodiscard]] static constexpr bool CullReflectionCategory( const U16 flags, const bool grass,
                                                                 const bool tree, const bool dynamic ) noexcept
    {
        if ( grass )
        {
            return (flags & to_base( CullOptions::CULL_REFLECTION_GRASS )) != 0u;
        }
        if ( tree )
        {
            return (flags & to_base( CullOptions::CULL_REFLECTION_TREES )) != 0u;
        }
        return dynamic && (flags & to_base( CullOptions::CULL_REFLECTION_DYNAMIC_OBJECTS )) != 0u;
    }

    [[nodiscard]] static constexpr bool KeepAnySize( const U16 flags, const bool isMarkedCaster, const bool isContainer ) noexcept
    {
        return (isMarkedCaster || isContainer) && (flags & to_base( CullOptions::KEEP_ANY_SIZE_CASTERS )) != 0u;
    }

    static void FrustumCull(const NodeCullParams& params, U16 cullFlags, const SceneGraph& sceneGraph, const SceneState& sceneState, PlatformContext& context, VisibleNodeList<>& nodesOut);
    static void FrustumCull(const PlatformContext& context, const NodeCullParams& params, const U16 cullFlags, const vector<SceneGraphNode*>& nodes, VisibleNodeList<>& nodesOut); ///< Keeps the order of 'nodes'
    static void ToVisibleNodes(const Camera* camera, const vector<SceneGraphNode*>& nodes, VisibleNodeList<>& nodesOut);

private:
    [[nodiscard]] static U32 FilterMask( const PlatformContext& context ) noexcept;

    static void PostCullNodes(const NodeCullParams& params, U16 cullFlags, U32 filterMask, VisibleNodeList<>& nodesInOut);
    static void FrustumCullNode(SceneGraphNode* currentNode, const NodeCullParams& params, U16 cullFlags, U8 recursionLevel, VisibleNodeList<>& nodes);
};

}  // namespace Divide

#endif //DVD_RENDER_PASS_CULLER_H_
