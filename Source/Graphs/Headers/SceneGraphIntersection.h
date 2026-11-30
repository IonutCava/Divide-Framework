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
        bool _activeCollider = false;
        SceneNodeType _type = SceneNodeType::COUNT;
    };

    template<typename ResolveNode>
    void MergeSceneRayHits(const SGNIntersectionParams& params, const PhysicsQueryStatus status,
                           const vector<SGNRayResult>& boundsHits, vector<SGNRayResult>& results,
                           const ResolveNode& resolveNode)
    {
        for (const SGNRayResult& hit : boundsHits)
        {
            const SceneRayNodeInfo node = resolveNode(hit.sgnGUID);
            if (node._found && (status == PhysicsQueryStatus::UNAVAILABLE || !node._activeCollider))
            {
                results.push_back(hit);
            }
        }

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
            return a.sgnGUID != b.sgnGUID ? a.sgnGUID < b.sgnGUID : a.dist < b.dist;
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
