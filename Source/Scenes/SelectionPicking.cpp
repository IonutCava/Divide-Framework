// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/SelectionPicking.h"

#include "Core/Time/Headers/ApplicationTimer.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/SelectionComponent.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] bool TypeAllowed(const PickTypeMask excluded, const SceneNodeType type) noexcept
        {
            return (excluded & PickTypeBit(type)) == 0u;
        }

        [[nodiscard]] bool HasEnabledSelection(const SceneGraphNode& node)
        {
            const SelectionComponent* selection = node.get<SelectionComponent>();
            return selection != nullptr && selection->enabled();
        }

        [[nodiscard]] bool AcceptedByFilter(const PickQuery& query, const SceneGraphNode& node, I32& priorityOut)
        {
            priorityOut = 0;
            return query._filter == nullptr || (*query._filter)(node, priorityOut);
        }

        [[nodiscard]] bool IsSelfOrDescendant(const SceneGraphNode* node, const SceneGraphNode* ancestor) noexcept
        {
            for (; node != nullptr; node = node->parent())
            {
                if (node == ancestor)
                {
                    return true;
                }
            }
            return false;
        }

        /// Matches Camera::unProject, using the snapshot's cached inverse matrices
        [[nodiscard]] float3 PickRayDirection(const CameraSnapshot& snapshot, const Rect<I32>& viewport, const float2 window) noexcept
        {
            const float2 ndc
            {
                (window.x - to_F32(viewport.x)) / (to_F32(viewport.z) * 0.5f) - 1.f,
                (window.y - to_F32(viewport.y)) / (to_F32(viewport.w) * 0.5f) - 1.f
            };
            const float2 eyeSpace = (snapshot._invProjectionMatrix * float4{ ndc.x, ndc.y, 0.f, 1.f }).xy;
            return Normalized((snapshot._invViewMatrix * float4{ eyeSpace.x, eyeSpace.y, -1.f, 0.f }).xyz);
        }

        /// Window-space box of the OBB's corners. False when a corner is behind the camera, where projection breaks.
        [[nodiscard]] bool ProjectBounds(const CameraSnapshot& snapshot, const Rect<I32>& viewport, const OBB& obb, PickScreenBox& boxOut) noexcept
        {
            boxOut._min = { F32_MAX, F32_MAX };
            boxOut._max = { -F32_MAX, -F32_MAX };
            for (U8 i = 0u; i < 8u; ++i)
            {
                const float4 clip = snapshot._projectionMatrix * (snapshot._viewMatrix * float4{ obb.cornerPoint(i), 1.f });
                if (clip.w <= snapshot._zPlanes.x)
                {
                    return false;
                }
                const float2 window
                {
                    to_F32(viewport.x) + (clip.x / clip.w + 1.f) * 0.5f * to_F32(viewport.z),
                    to_F32(viewport.y) + (clip.y / clip.w + 1.f) * 0.5f * to_F32(viewport.w)
                };
                boxOut._min = { std::min(boxOut._min.x, window.x), std::min(boxOut._min.y, window.y) };
                boxOut._max = { std::max(boxOut._max.x, window.x), std::max(boxOut._max.y, window.y) };
            }
            return true;
        }
    } // namespace

    SelectionPicker::SelectionPicker(SceneGraph& sceneGraph) noexcept
        : _sceneGraph(sceneGraph)
    {
    }

    SceneGraphNode* SelectionPicker::pointTarget(SceneGraphNode* hitNode, const PickQuery& query, I32& priorityOut) const
    {
        if (query._eligibility == PickEligibility::EDITOR)
        {
            return TypeAllowed(query._editorExcludedTypes, hitNode->getNode().type()) && AcceptedByFilter(query, *hitNode, priorityOut)
                 ? hitNode
                 : nullptr;
        }

        // A mesh's selection component covers the submeshes its colliders belong to
        SceneGraphNode* target = hitNode;
        if (!HasEnabledSelection(*target) && target->getNode().type() == SceneNodeType::TYPE_SUBMESH)
        {
            target = target->parent();
        }
        return target != nullptr && HasEnabledSelection(*target) && AcceptedByFilter(query, *target, priorityOut) ? target : nullptr;
    }

    bool SelectionPicker::rectEligible(const SceneGraphNode& node, const PickQuery& query, I32& priorityOut) const
    {
        if (query._eligibility == PickEligibility::EDITOR)
        {
            const SceneNodeType type = node.getNode().type();
            if (!TypeAllowed(query._editorExcludedTypes, type))
            {
                return false;
            }
            // A submesh is covered by its mesh's samples when the mesh itself is pickable
            if (type == SceneNodeType::TYPE_SUBMESH && node.parent() != nullptr &&
                TypeAllowed(query._editorExcludedTypes, node.parent()->getNode().type()))
            {
                return false;
            }
        }
        else if (!HasEnabledSelection(node))
        {
            return false;
        }
        return AcceptedByFilter(query, node, priorityOut);
    }

    bool SelectionPicker::occludes(const I64 guid) const
    {
        const SceneGraphNode* node = _sceneGraph.findNode(guid);
        return node != nullptr && (NON_OCCLUDING_PICK_TYPES & PickTypeBit(node->getNode().type())) == 0u;
    }

    void SelectionPicker::castRay(const Ray& ray, const float2 range)
    {
        SGNIntersectionParams params{};
        params._ray = ray;
        params._range = range;
        params._includeTransformNodes = true;
        DIVIDE_UNUSED(_sceneGraph.intersect(params, _rayHits, _rayScratch));
        ++_stats._rays;
    }

    bool SelectionPicker::pickPoint(const Ray& ray, const float2 range, const PickQuery& query, PickHit& hitOut)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Scene);

        const D64 startUS = Time::App::ElapsedMicroseconds();
        ++_stats._pointPicks;

        hitOut = {};
        castRay(ray, range);

        I32 priority = 0;
        SceneGraphNode* target = nullptr;
        const I32 index = FirstVisibleHit(_rayHits,
            [&](const SGNRayResult& hit)
            {
                SceneGraphNode* hitNode = _sceneGraph.findNode(hit.sgnGUID);
                target = hitNode != nullptr ? pointTarget(hitNode, query, priority) : nullptr;
                return target != nullptr;
            },
            [&](const SGNRayResult& hit)
            {
                return occludes(hit.sgnGUID);
            });

        if (index != -1)
        {
            hitOut = { target->getGUID(), _rayHits[index].dist, priority };
        }

        _stats._timeUS += Time::App::ElapsedMicroseconds() - startUS;
        return index != -1;
    }

    bool SelectionPicker::pickRect(const Camera& camera, const Rect<I32>& viewport, const Rect<I32>& rect, const PickQuery& query, vector<PickHit>& hitsOut)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Scene);

        const D64 startUS = Time::App::ElapsedMicroseconds();
        ++_stats._rectPicks;

        hitsOut.clear();
        _rectCandidates.clear();

        const CameraSnapshot& snapshot = camera.snapshot();
        const Frustum& frustum = camera.getFrustum();
        const PickScreenBox rectBox
        {
            { to_F32(rect.x), to_F32(rect.y) },
            { to_F32(rect.x + rect.z), to_F32(rect.y + rect.w) }
        };
        const PickScreenBox viewportBox
        {
            { to_F32(viewport.x), to_F32(viewport.y) },
            { to_F32(viewport.x + viewport.z), to_F32(viewport.y + viewport.w) }
        };

        bool full = false;
        for (U8 t = 0u; t < to_U8(SceneNodeType::COUNT) && !full; ++t)
        {
            const SceneNodeType type = static_cast<SceneNodeType>(t);
            if (query._eligibility == PickEligibility::EDITOR && !TypeAllowed(query._editorExcludedTypes, type))
            {
                continue;
            }

            for (SceneGraphNode* node : _sceneGraph.getNodesByType(type))
            {
                const BoundsComponent* bounds = node->get<BoundsComponent>();
                I32 priority = 0;
                if (bounds == nullptr || !rectEligible(*node, query, priority))
                {
                    continue;
                }

                I8 planeCache = -1;
                if (frustum.ContainsSphere(bounds->getBoundingSphere(), planeCache) == FrustumCollision::FRUSTUM_OUT)
                {
                    continue;
                }

                PickScreenBox box;
                if (!ProjectBounds(snapshot, viewport, bounds->getOBB(), box))
                {
                    // Partly behind the camera: any point of the viewport may show it
                    box = viewportBox;
                }

                RectCandidate candidate{};
                candidate._sampleCount = RectSamplePoints(box, rectBox, Config::Selection::RECT_SAMPLE_CORNER_INSET, candidate._samples);
                if (candidate._sampleCount == 0u)
                {
                    continue;
                }
                candidate._node = node;
                candidate._priority = priority;
                _rectCandidates.push_back(candidate);
                if (_rectCandidates.size() == Config::Selection::MAX_RECT_CANDIDATES)
                {
                    full = true;
                    break;
                }
            }
        }

        _stats._candidates += to_U32(_rectCandidates.size());

        for (const RectCandidate& candidate : _rectCandidates)
        {
            for (U8 s = 0u; s < candidate._sampleCount; ++s)
            {
                castRay(Ray{ snapshot._eye, PickRayDirection(snapshot, viewport, candidate._samples[s]) }, snapshot._zPlanes);
                const I32 index = FirstVisibleHit(_rayHits,
                    [&](const SGNRayResult& hit)
                    {
                        return IsSelfOrDescendant(_sceneGraph.findNode(hit.sgnGUID), candidate._node);
                    },
                    [&](const SGNRayResult& hit)
                    {
                        return occludes(hit.sgnGUID);
                    });
                if (index != -1)
                {
                    hitsOut.push_back({ candidate._node->getGUID(), _rayHits[index].dist, candidate._priority });
                    break;
                }
            }
        }

        std::sort(hitsOut.begin(), hitsOut.end(), PickHitBefore);

        _stats._timeUS += Time::App::ElapsedMicroseconds() - startUS;
        return !hitsOut.empty();
    }
} // namespace Divide
