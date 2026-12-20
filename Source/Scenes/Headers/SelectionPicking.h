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
#ifndef DVD_SELECTION_PICKING_H_
#define DVD_SELECTION_PICKING_H_

#include "SelectionPickingCore.h"
#include "Physics/Headers/PhysicsAPIWrapper.h"

#include <EASTL/fixed_function.h>

namespace Divide
{
    class Camera;
    struct CameraSnapshot;
    class SceneGraph;
    class SceneGraphNode;

    /// Who decides what a pick may return
    enum class PickEligibility : U8
    {
        /// Every node whose type the viewport pick filter allows
        EDITOR = 0,
        /// Only nodes with an enabled SelectionComponent
        GAME,
        COUNT
    };

    /// One bit per SceneNodeType
    using PickTypeMask = U32;
    static_assert(to_base(SceneNodeType::COUNT) <= sizeof(PickTypeMask) * 8u);

    [[nodiscard]] constexpr PickTypeMask PickTypeBit(const SceneNodeType type) noexcept
    {
        return PickTypeMask{ 1u } << to_base(type);
    }

    /// Types the editor viewport does not pick by default; the Solution Explorer still selects them
    constexpr PickTypeMask DEFAULT_EDITOR_PICK_EXCLUSIONS = PickTypeBit(SceneNodeType::TYPE_TRANSFORM) |
                                                            PickTypeBit(SceneNodeType::TYPE_TERRAIN) |
                                                            PickTypeBit(SceneNodeType::TYPE_WATER) |
                                                            PickTypeBit(SceneNodeType::TYPE_SKY) |
                                                            PickTypeBit(SceneNodeType::TYPE_PARTICLE_EMITTER) |
                                                            PickTypeBit(SceneNodeType::TYPE_INFINITEPLANE) |
                                                            PickTypeBit(SceneNodeType::TYPE_VEGETATION);

    /// Types whose collision shapes never block a pick
    constexpr PickTypeMask NON_OCCLUDING_PICK_TYPES = PickTypeBit(SceneNodeType::TYPE_WATER) |
                                                      PickTypeBit(SceneNodeType::TYPE_SKY) |
                                                      PickTypeBit(SceneNodeType::TYPE_PARTICLE_EMITTER) |
                                                      PickTypeBit(SceneNodeType::TYPE_VEGETATION);

    /// Game-side candidate filter: return false to reject the node, or adjust its priority
    using PickFilter = eastl::fixed_function<2 * sizeof(void*), bool(const SceneGraphNode&, I32&)>;

    struct PickQuery
    {
        /// Borrowed for this query only. Explicit tool volumes are independent of the ordinary node type mask.
        std::span<const EditorPickBox> _editorBoxes{};
        const PickFilter* _filter = nullptr;
        PickTypeMask _editorExcludedTypes = DEFAULT_EDITOR_PICK_EXCLUSIONS;
        PickEligibility _eligibility = PickEligibility::GAME;
    };

    /// Accumulated since the last reset; read by the selection [PerfMetrics] line
    struct PickStats
    {
        D64 _timeUS = 0.0;
        U32 _pointPicks = 0u;
        U32 _rectPicks = 0u;
        U32 _rays = 0u;
        U32 _candidates = 0u;
    };

    /// Point and rectangle selection queries for one scene graph. Occlusion comes from collision shapes only, so picks
    /// are deterministic and need no GPU. Not thread safe: run picks on the game thread.
    class SelectionPicker final
    {
    public:
        explicit SelectionPicker(SceneGraph& sceneGraph);

        /// The pick ray through a window point (bottom-left origin) and the ray distances between the camera's near and
        /// far planes. Orthographic cameras get parallel rays from the near plane.
        static void ScreenPickRay(const CameraSnapshot& snapshot, const Rect<I32>& viewport, float2 window, Ray& rayOut, float2& rangeOut) noexcept;

        /// The best eligible node by PickHitBefore along the ray, before the first collision shape that hides what is
        /// behind it. Returns false when there is none.
        [[nodiscard]] bool pickPoint(const Ray& ray, float2 range, const PickQuery& query, PickHit& hitOut);

        /// Eligible nodes with at least one visible sample inside `rect`. `viewport` and `rect` are window
        /// coordinates with a bottom-left origin. Replaces hitsOut, ordered by PickHitBefore. Updates the camera first.
        /// Above Config::Selection::MAX_RECT_CANDIDATES, only the highest priority, then nearest, candidates are tested.
        bool pickRect(Camera& camera, const Rect<I32>& viewport, const Rect<I32>& rect, const PickQuery& query, vector<PickHit>& hitsOut);

        [[nodiscard]] const PickStats& stats() const noexcept { return _stats; }
        void resetStats() noexcept { _stats = {}; }

    private:
        struct RectCandidate
        {
            std::array<float2, Config::Selection::RECT_SAMPLES_PER_CANDIDATE> _samples;
            SceneGraphNode* _node = nullptr;
            SceneGraphNode* _target = nullptr;
            const OBB* _editorBox = nullptr;
            I32 _priority = 0;
            /// Distance from the eye to the bounding sphere; ranks candidates when there are more than the cap
            F32 _dist = 0.f;
            U8 _sampleCount = 0u;
        };

        /// The node a point hit selects, or nullptr when the hit is not eligible
        [[nodiscard]] SceneGraphNode* pointTarget(SceneGraphNode* hitNode, const PickQuery& query, I32& priorityOut) const;
        /// The node a rectangle candidate selects when `node`'s bounds are visible, or nullptr when ineligible
        [[nodiscard]] SceneGraphNode* rectTarget(SceneGraphNode* node, const PickQuery& query, I32& priorityOut) const;
        [[nodiscard]] bool occludes(I64 guid) const;
        void castRay(const Ray& ray, float2 range);

        SceneGraph& _sceneGraph;
        vector<SGNRayResult> _rayHits;
        vector<RectCandidate> _rectCandidates;
        PhysicsRayQueryScratch _rayScratch;
        PickStats _stats;
    };
} // namespace Divide

#endif //DVD_SELECTION_PICKING_H_
