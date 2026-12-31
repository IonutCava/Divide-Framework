/*
   Copyright (c) 2018-2026 DIVIDE-Studio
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

/*The system is similar to the one used in Torque3D (RenderPassMgr / RenderBinManager) as it was used as an inspiration.
  All credit goes to GarageGames for the idea:
  - http://garagegames.com/
  - https://github.com/GarageGames/Torque3D
  */

#pragma once
#ifndef DVD_RENDER_BIN_H_
#define DVD_RENDER_BIN_H_

#include "Core/Headers/PoolHandle.h"

namespace Divide {

using RenderBinGeometrySortKey = std::array<PoolHandle, 2u>;

struct Task;
class GFXDevice;
class TaskPool;
class SceneGraphNode;
class RenderingComponent;
struct RenderPackage;
struct RenderStagePass;

namespace GFX {
    class CommandBuffer;
};

struct RenderBinItem {
    RenderingComponent* _renderable{ nullptr };
    /// The renderable's package for the pass that filled the bin. The renderable owns it and never moves it.
    RenderPackage* _package{ nullptr };
    size_t _stateHash{ 0u };
    I64 _shaderKey{ I64_LOWEST };
    I64 _textureKey{ I64_LOWEST };
    RenderBinGeometrySortKey _geometrySortKey{};
    F32 _distanceToCameraSq{ 0.f };
    bool _hasTransparency{ false };
};

[[nodiscard]] inline bool RenderBinGeometrySortKeyLess(const RenderBinGeometrySortKey& lhs,
                                                       const RenderBinGeometrySortKey& rhs) noexcept
{
    for (size_t i = 0u; i < lhs.size(); ++i)
    {
        const PoolHandle& left = lhs[i];
        const PoolHandle& right = rhs[i];
        if (left._id != right._id)
        {
            return left._id < right._id;
        }
        if (left._generation != right._generation)
        {
            return left._generation < right._generation;
        }
        if (left._tag != right._tag)
        {
            return left._tag < right._tag;
        }
    }

    return false;
}

/// Groups items that can share a draw call: by shader, then render state, albedo texture and geometry buffers. Nearer items come first within a group.
[[nodiscard]] inline bool RenderBinItemStateLess( const RenderBinItem& lhs, const RenderBinItem& rhs ) noexcept
{
    if ( lhs._shaderKey != rhs._shaderKey )
    {
        return lhs._shaderKey < rhs._shaderKey;
    }
    if ( lhs._stateHash != rhs._stateHash )
    {
        return lhs._stateHash < rhs._stateHash;
    }
    if ( lhs._textureKey != rhs._textureKey )
    {
        return lhs._textureKey < rhs._textureKey;
    }
    if ( lhs._geometrySortKey != rhs._geometrySortKey )
    {
        return RenderBinGeometrySortKeyLess( lhs._geometrySortKey, rhs._geometrySortKey );
    }

    return lhs._distanceToCameraSq < rhs._distanceToCameraSq;
}

/// Same grouping, but every item without transparency comes before the first one with it
[[nodiscard]] inline bool RenderBinItemStateAlphaLastLess( const RenderBinItem& lhs, const RenderBinItem& rhs ) noexcept
{
    if ( lhs._hasTransparency != rhs._hasTransparency )
    {
        return rhs._hasTransparency;
    }

    return RenderBinItemStateLess( lhs, rhs );
}

enum class RenderingOrder : U8 {
    NONE = 0,
    FRONT_TO_BACK,
    BACK_TO_FRONT,
    BY_STATE,
    BY_STATE_ALPHA_LAST,
    COUNT
};

//Bins can hold certain node types. This is also the order in which nodes will be rendered!
enum class RenderBinType : U8 {
    OPAQUE,      ///< Opaque objects will occlude a lot of the terrain and terrain is REALLY expensive to render, so maybe draw them first?
    WATER,       ///< Water might end up being as expensive as terrain, so these will probably need reshuffling
    TERRAIN,     ///< Actual terrain. It should cover most of the remaining empty screen space
    TERRAIN_AUX, ///< E.g. infinite ground plane
    SKY,         ///< Sky needs to be drawn after ALL opaque geometry to save on fillrate
    ALPHA_TESTED,///< Cutout geometry (e.g. foliage) is absent from the opaque depth pre-pass and draws before the opaque main pass
    TRANSLUCENT, ///< Translucent items use a [0.0...1.0] alpha value supplied via an opacity map or via the albedo's alpha channel
    IMPOSTOR,    ///< Impostors should be overlayed over everything since they are a debugging tool
    COUNT
};

namespace Names {
    static const char* renderBinType[] = {
        "OPAQUE", "WATER", "TERRAIN", "TERRAIN_AUX", "SKY", "ALPHA_TESTED", "TRANSLUCENT", "IMPOSTOR", "UNKNOWN"
    };
};

static_assert(std::size( Names::renderBinType ) == to_base( RenderBinType::COUNT ) + 1, "RenderBinType name array out of sync!");

/// The render bins a colour or depth pass draws. Shadow passes draw every bin.
enum class RenderBinContent : U8 {
    OPAQUE,       ///< Every bin except alpha-tested and translucent ones: the depth pre-pass and the opaque main pass
    ALPHA_TESTED, ///< Cutout geometry drawn before the opaque main pass, which it hides
    TRANSLUCENT,  ///< Blended geometry: weighted OIT or sorted forward transparency
    COUNT
};

class SceneRenderState;
class RenderPassManager;

enum class RenderQueueListType : U8 {
    OCCLUDERS = 0,
    OCCLUDEES,
    COUNT
};

class RenderBin;
struct RenderQueuePackage {
    RenderingComponent* _rComp = nullptr;
    RenderPackage* _rPackage = nullptr;
};

using RenderQueuePackages = vector<RenderQueuePackage>;

/// This class contains a list of "RenderBinItem"'s and stores them sorted depending on designation
class RenderBin {
   public:
    using RenderBinStack = vector<RenderBinItem>;
    using SortedQueue = vector<RenderingComponent*>;
    using SortedQueues = std::array<SortedQueue, to_base(RenderBinType::COUNT)>;

    RenderBin() = default;

    void sort(TaskPool& pool, RenderBinType type, RenderingOrder renderOrder);
    void populateRenderQueue(RenderQueuePackages& queueInOut) const;
    void postRender(const SceneRenderState& renderState, RenderStagePass stagePass, GFX::CommandBuffer& bufferInOut);

    /// Single threaded. Grows the bin's storage to hold `maxItems` more nodes, so a parallel fill through addNodeToBin never allocates or overflows.
    /// The bound must hold for every thread that appends before the next clear (e.g. the number of visible nodes being distributed over the bins).
    void reserveForAppend(U32 maxItems);
    /// Thread safe once reserveForAppend has made room for the item
    void addNodeToBin(const SceneGraphNode* sgn, RenderStagePass renderStagePass, F32 minDistToCameraSq);
    void clear() noexcept;

    [[nodiscard]]       U32            getSortedNodes(SortedQueue& nodes) const;
    [[nodiscard]]       U32            getBinSize()                       const noexcept;
    [[nodiscard]]       U32            capacity()                         const noexcept { return to_U32( _renderBinStack.size() ); }
    [[nodiscard]] const RenderBinItem& getItem(const U32 index)           const;

    [[nodiscard]] inline bool          empty()                  const noexcept { return getBinSize() == 0; }

   private:
    std::atomic_uint _renderBinIndex{ 0u };
    RenderBinStack _renderBinStack;
    vector<RenderBinItem> _sortScratch;
};

FWD_DECLARE_MANAGED_CLASS(RenderBin);

};  // namespace Divide

#endif //DVD_RENDER_BIN_H_
