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
#ifndef DVD_SELECTION_PICKING_CORE_H_
#define DVD_SELECTION_PICKING_CORE_H_

#include "Core/Math/BoundingVolumes/Headers/OBB.h"
#include "Graphs/Headers/SceneNodeFwd.h"

namespace Divide
{
    class SceneGraphNode;

    struct EditorPickBox
    {
        OBB _box;
        SceneGraphNode* _node;
    };

    /// Clip an editor volume query against the same sorted collision hits as an ordinary pick.
    template<typename IsOccluder>
    [[nodiscard]] float2 VisiblePickRange( const vector<SGNRayResult>& hits, float2 range, const IsOccluder& isOccluder )
    {
        for ( const SGNRayResult& hit : hits )
        {
            if ( hit.collider && !hit.inside && hit.dist > 0.f && isOccluder( hit ) )
            {
                range.y = std::min( range.y, hit.dist );
                break;
            }
        }
        return range;
    }

    [[nodiscard]] inline F32 PickBoxDistance( const OBB& box, const IntersectionRay& ray, const float2 range ) noexcept
    {
        const RayResult result = box.intersect( ray, range.x, range.y );
        return result.hit && !result.inside && result.dist > 0.f ? result.dist : F32_MAX;
    }

    /// One selection result. Picks order results by priority (highest first), then distance, then GUID.
    struct PickHit
    {
        I64 _guid = -1;
        F32 _dist = F32_MAX;
        I32 _priority = 0;

        [[nodiscard]] bool operator==(const PickHit&) const noexcept = default;
    };

    [[nodiscard]] inline bool PickHitBefore(const PickHit& a, const PickHit& b) noexcept
    {
        if (a._priority != b._priority)
        {
            return a._priority > b._priority;
        }
        if (a._dist != b._dist)
        {
            return a._dist < b._dist;
        }
        return a._guid < b._guid;
    }

    /// Keep only the best hit by PickHitBefore for each GUID, then sort the surviving hits by PickHitBefore
    inline void DeduplicateAndSortPickHits(vector<PickHit>& hitsInOut)
    {
        std::sort(hitsInOut.begin(), hitsInOut.end(), [](const PickHit& a, const PickHit& b) noexcept
        {
            if (a._guid != b._guid)
            {
                return a._guid < b._guid;
            }
            return PickHitBefore(a, b);
        });
        hitsInOut.erase(std::unique(hitsInOut.begin(), hitsInOut.end(), [](const PickHit& a, const PickHit& b) noexcept
        {
            return a._guid == b._guid;
        }), hitsInOut.end());
        std::sort(hitsInOut.begin(), hitsInOut.end(), PickHitBefore);
    }

    /// Window-space box (bottom-left origin) of a candidate's projected bounds
    struct PickScreenBox
    {
        float2 _min{ 0.f, 0.f };
        float2 _max{ 0.f, 0.f };
    };

    /// Screen points to cast rectangle-pick rays through: the centre of the part of `box` inside `rect`, then its
    /// corners moved toward that centre by `cornerInset` of the half extent. Returns how many points were written.
    template<size_t N>
    [[nodiscard]] U8 RectSamplePoints(const PickScreenBox& box, const PickScreenBox& rect, const F32 cornerInset, std::array<float2, N>& pointsOut) noexcept
    {
        static_assert(N >= 1u);

        const float2 lo{ std::max(box._min.x, rect._min.x), std::max(box._min.y, rect._min.y) };
        const float2 hi{ std::min(box._max.x, rect._max.x), std::min(box._max.y, rect._max.y) };
        if (lo.x > hi.x || lo.y > hi.y)
        {
            return 0u;
        }

        const float2 centre = (lo + hi) * 0.5f;
        const float2 half = (hi - lo) * (0.5f * (1.f - cornerInset));
        const std::array<float2, 4> corners
        {
            float2{ centre.x - half.x, centre.y - half.y },
            float2{ centre.x + half.x, centre.y - half.y },
            float2{ centre.x + half.x, centre.y + half.y },
            float2{ centre.x - half.x, centre.y + half.y }
        };

        U8 count = 0u;
        pointsOut[count++] = centre;
        for (const float2& corner : corners)
        {
            if (count == N)
            {
                break;
            }
            pointsOut[count++] = corner;
        }
        return count;
    }

    /// Index of the first hit along a ray, sorted by distance, that `isTarget` accepts before a collision shape that
    /// `isOccluder` accepts blocks the ray; -1 when there is none. Hits containing the ray origin are skipped, and
    /// bounds fallbacks never block. Hits at the occluder's distance still count.
    template<typename IsTarget, typename IsOccluder>
    [[nodiscard]] I32 FirstVisibleHit(const vector<SGNRayResult>& sortedHits, const IsTarget& isTarget, const IsOccluder& isOccluder)
    {
        F32 occluderDist = F32_MAX;
        const I32 count = to_I32(sortedHits.size());
        for (I32 i = 0; i < count; ++i)
        {
            const SGNRayResult& hit = sortedHits[i];
            if (hit.dist > occluderDist)
            {
                break;
            }
            if (hit.inside || hit.dist <= 0.f)
            {
                continue;
            }
            if (isTarget(hit))
            {
                return i;
            }
            if (hit.collider && isOccluder(hit))
            {
                // Hits at the same distance as the occluder are coplanar with it and still count
                occluderDist = hit.dist;
            }
        }
        return -1;
    }

    /// The best hit by PickHitBefore among those `evaluate` accepts before a collision shape that `isOccluder` accepts
    /// blocks the ray. `evaluate(hit, pickOut)` fills pickOut for an accepted hit. Hits containing the ray origin are
    /// skipped, bounds fallbacks never block, and hits at the occluder's distance still count. Returns false when
    /// nothing was accepted.
    template<typename Evaluate, typename IsOccluder>
    [[nodiscard]] bool BestVisibleHit(const vector<SGNRayResult>& sortedHits, const Evaluate& evaluate, const IsOccluder& isOccluder, PickHit& bestOut)
    {
        bool found = false;
        F32 occluderDist = F32_MAX;
        for (const SGNRayResult& hit : sortedHits)
        {
            if (hit.dist > occluderDist)
            {
                break;
            }
            if (hit.inside || hit.dist <= 0.f)
            {
                continue;
            }
            PickHit candidate{};
            if (evaluate(hit, candidate) && (!found || PickHitBefore(candidate, bestOut)))
            {
                bestOut = candidate;
                found = true;
            }
            if (hit.collider && isOccluder(hit))
            {
                occluderDist = hit.dist;
            }
        }
        return found;
    }
} // namespace Divide

#endif //DVD_SELECTION_PICKING_CORE_H_
