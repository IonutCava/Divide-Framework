// Copyright (c) 2026 DIVIDE-Studio
#pragma once

#include "SceneNodeFwd.h"
#include "Physics/Headers/PhysicsAPIWrapper.h"

#include <algorithm>
#include <cmath>

namespace Divide
{
    struct SceneRayNodeInfo
    {
        bool _found = false;
        SceneNodeType _type = SceneNodeType::COUNT;
    };

    /// Filters, deduplicates by node and orders results in place. The vector already holds physics and eligible bounds hits.
    template<typename ResolveNode>
    void FinalizeSceneRayHits(const SGNIntersectionParams& params, vector<SGNRayResult>& results, const ResolveNode& resolveNode)
    {
        erase_if(results, [&](const SGNRayResult& hit)
        {
            if (hit.sgnGUID == -1 || !std::isfinite(hit.dist) || hit.dist < 0.f)
            {
                return true;
            }
            const SceneRayNodeInfo node = resolveNode(hit.sgnGUID);
            if (!node._found || (!params._includeTransformNodes && IsTransformNode(node._type)))
            {
                return true;
            }
            for (size_t i = 0; i < params._ignoredTypesCount; ++i)
            {
                if (node._type == params._ignoredTypes[i])
                {
                    return true;
                }
            }
            return false;
        });

        std::sort(results.begin(), results.end(), [](const SGNRayResult& a, const SGNRayResult& b)
        {
            // Per node, keep a collision-shape hit over a bounds hit so the node still occludes
            if (a.sgnGUID != b.sgnGUID)
            {
                return a.sgnGUID < b.sgnGUID;
            }
            return a.collider != b.collider ? a.collider : a.dist < b.dist;
        });
        results.erase(std::unique(results.begin(), results.end(), [](const SGNRayResult& a, const SGNRayResult& b)
        {
            return a.sgnGUID == b.sgnGUID;
        }), results.end());
        std::sort(results.begin(), results.end(), [](const SGNRayResult& a, const SGNRayResult& b)
        {
            return a.dist != b.dist ? a.dist < b.dist : a.sgnGUID < b.sgnGUID;
        });
    }
}
