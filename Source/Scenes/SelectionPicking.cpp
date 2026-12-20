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

        /// Window-space box of the part of the OBB in front of the near plane. False when none of it is.
        [[nodiscard]] bool ProjectBounds(const CameraSnapshot& snapshot, const Rect<I32>& viewport, const OBB& obb, PickScreenBox& boxOut) noexcept
        {
            std::array<float3, 8> viewCorners;
            bool beyondFar = true;
            for (U8 i = 0u; i < 8u; ++i)
            {
                viewCorners[i] = (snapshot._viewMatrix * float4{ obb.cornerPoint(i), 1.f }).xyz;
                beyondFar &= viewCorners[i].z < -snapshot._zPlanes.y;
            }
            if ( beyondFar )
            {
                return false;
            }

            boxOut._min = { F32_MAX, F32_MAX };
            boxOut._max = { -F32_MAX, -F32_MAX };
            bool any = false;
            const auto addPoint = [&](const float3& viewPoint) noexcept
            {
                const float4 clip = snapshot._projectionMatrix * float4{ viewPoint, 1.f };
                const float2 window
                {
                    to_F32(viewport.x) + (clip.x / clip.w + 1.f) * 0.5f * to_F32(viewport.z),
                    to_F32(viewport.y) + (clip.y / clip.w + 1.f) * 0.5f * to_F32(viewport.w)
                };
                boxOut._min = { std::min(boxOut._min.x, window.x), std::min(boxOut._min.y, window.y) };
                boxOut._max = { std::max(boxOut._max.x, window.x), std::max(boxOut._max.y, window.y) };
                any = true;
            };

            // Corners in front of the near plane, plus where the segments between front and back corners cross it.
            // Segments between any two corners stay inside the box, so the extra crossings never widen the result.
            const F32 nearZ = -snapshot._zPlanes.x;
            for (U8 i = 0u; i < 8u; ++i)
            {
                const bool inFrontI = viewCorners[i].z <= nearZ;
                if (inFrontI)
                {
                    addPoint(viewCorners[i]);
                }
                for (U8 j = i + 1u; j < 8u; ++j)
                {
                    if (inFrontI != (viewCorners[j].z <= nearZ))
                    {
                        const F32 t = (nearZ - viewCorners[i].z) / (viewCorners[j].z - viewCorners[i].z);
                        addPoint(viewCorners[i] + (viewCorners[j] - viewCorners[i]) * t);
                    }
                }
            }
            return any;
        }

        [[nodiscard]] SceneGraphNode* OwningMeshOrSelf(SceneGraphNode* node)
        {
            if (node == nullptr || node->getNode().type() != SceneNodeType::TYPE_SUBMESH)
            {
                return node;
            }
            for (SceneGraphNode* p = node->parent(); p != nullptr; p = p->parent())
            {
                const SceneNodeType type = p->getNode().type();
                if (type == SceneNodeType::TYPE_MESH)
                {
                    return p;
                }
                if (type != SceneNodeType::TYPE_TRANSFORM)
                {
                    break;
                }
            }
            return node;
        }
    } // namespace

    SelectionPicker::SelectionPicker(SceneGraph& sceneGraph)
        : _sceneGraph(sceneGraph)
    {
        _rayHits.reserve(64u);
        _rectCandidates.reserve(Config::Selection::MAX_RECT_CANDIDATES);
    }

    SceneGraphNode* SelectionPicker::pointTarget(SceneGraphNode* hitNode, const PickQuery& query, I32& priorityOut) const
    {
        if (query._eligibility == PickEligibility::EDITOR)
        {
            return TypeAllowed(query._editorExcludedTypes, hitNode->getNode().type()) && AcceptedByFilter(query, *hitNode, priorityOut)
                 ? hitNode
                 : nullptr;
        }

        // A mesh's selection component covers its submeshes even across intermediate transform nodes
        SceneGraphNode* target = OwningMeshOrSelf(hitNode);
        return target != nullptr && HasEnabledSelection(*target) && AcceptedByFilter(query, *target, priorityOut) ? target : nullptr;
    }

    SceneGraphNode* SelectionPicker::rectTarget(SceneGraphNode* node, const PickQuery& query, I32& priorityOut) const
    {
        if (query._eligibility == PickEligibility::EDITOR)
        {
            const SceneNodeType type = node->getNode().type();
            if (!TypeAllowed(query._editorExcludedTypes, type))
            {
                return nullptr;
            }
            // A submesh is covered by its owning mesh's samples when the mesh itself is pickable
            if (type == SceneNodeType::TYPE_SUBMESH)
            {
                const SceneGraphNode* owner = OwningMeshOrSelf(node);
                if (owner != node && TypeAllowed(query._editorExcludedTypes, owner->getNode().type()))
                {
                    return nullptr;
                }
            }
            return AcceptedByFilter(query, *node, priorityOut) ? node : nullptr;
        }

        SceneGraphNode* target = OwningMeshOrSelf(node);
        return target != nullptr && HasEnabledSelection(*target) && AcceptedByFilter(query, *target, priorityOut) ? target : nullptr;
    }

    bool SelectionPicker::occludes(const I64 guid) const
    {
        const SceneGraphNode* node = _sceneGraph.findNodeByGUID(guid);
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

    void SelectionPicker::ScreenPickRay(const CameraSnapshot& snapshot, const Rect<I32>& viewport, const float2 window, Ray& rayOut, float2& rangeOut) noexcept
    {
        const float2 ndc
        {
            (window.x - to_F32(viewport.x)) / (to_F32(viewport.z) * 0.5f) - 1.f,
            (window.y - to_F32(viewport.y)) / (to_F32(viewport.w) * 0.5f) - 1.f
        };
        const float2 viewXY = (snapshot._invProjectionMatrix * float4{ ndc.x, ndc.y, 0.f, 1.f }).xy;

        if (snapshot._isOrthoCamera)
        {
            // Start on the near plane: orthographic near planes may sit behind the eye
            rayOut._origin = (snapshot._invViewMatrix * float4{ viewXY.x, viewXY.y, -snapshot._zPlanes.x, 1.f }).xyz;
            rayOut._direction = Normalized((snapshot._invViewMatrix * float4{ 0.f, 0.f, -1.f, 0.f }).xyz);
            rangeOut = { 0.f, snapshot._zPlanes.y - snapshot._zPlanes.x };
            return;
        }

        // The near and far planes are view depths; along a ray off the view axis they sit further away
        const float3 viewDirection = Normalized(float3{ viewXY.x, viewXY.y, -1.f });
        const F32 depthPerDistance = -viewDirection.z;
        rayOut._origin = snapshot._eye;
        rayOut._direction = Normalized((snapshot._invViewMatrix * float4{ viewDirection, 0.f }).xyz);
        rangeOut = { snapshot._zPlanes.x / depthPerDistance, snapshot._zPlanes.y / depthPerDistance };
    }

    bool SelectionPicker::pickPoint(const Ray& ray, const float2 range, const PickQuery& query, PickHit& hitOut)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Scene);

        const D64 startUS = Time::App::ElapsedMicroseconds();
        ++_stats._pointPicks;

        hitOut = {};
        castRay(ray, range);

        bool found = BestVisibleHit(_rayHits,
            [&](const SGNRayResult& hit, PickHit& pickOut)
            {
                SceneGraphNode* hitNode = _sceneGraph.findNodeByGUID(hit.sgnGUID);
                I32 priority = 0;
                const SceneGraphNode* target = hitNode != nullptr ? pointTarget(hitNode, query, priority) : nullptr;
                if (target == nullptr)
                {
                    return false;
                }
                pickOut = { target->getGUID(), hit.dist, priority };
                return true;
            },
            [&](const SGNRayResult& hit)
            {
                return occludes(hit.sgnGUID);
            },
            hitOut);

        if ( query._eligibility == PickEligibility::EDITOR && !query._editorBoxes.empty() )
        {
            const IntersectionRay boxRay = GetIntersectionRay( ray );
            const float2 visible = VisiblePickRange( _rayHits, range, [this]( const SGNRayResult& hit )
            {
                return occludes( hit.sgnGUID );
            } );
            for ( const EditorPickBox& box : query._editorBoxes )
            {
                const F32 distance = PickBoxDistance( box._box, boxRay, visible );
                I32 priority = 0;
                if ( distance == F32_MAX || !AcceptedByFilter( query, *box._node, priority ) )
                {
                    continue;
                }
                const PickHit candidate{ box._node->getGUID(), distance, priority };
                if ( !found || PickHitBefore( candidate, hitOut ) )
                {
                    hitOut = candidate;
                    found = true;
                }
            }
        }

        _stats._timeUS += Time::App::ElapsedMicroseconds() - startUS;
        return found;
    }

    bool SelectionPicker::pickRect(Camera& camera, const Rect<I32>& viewport, const Rect<I32>& rect, const PickQuery& query, vector<PickHit>& hitsOut)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Scene);

        const D64 startUS = Time::App::ElapsedMicroseconds();
        ++_stats._rectPicks;

        hitsOut.clear();
        _rectCandidates.clear();

        // Matrices and frustum must agree even when the camera moved since its last update
        DIVIDE_UNUSED(camera.updateLookAt());
        const CameraSnapshot& snapshot = camera.snapshot();
        const Frustum& frustum = camera.getFrustum();

        // Bounded top-K: the heap front is the worst kept candidate (lowest priority, then furthest)
        const auto rectCandidateBefore = [](const RectCandidate& a, const RectCandidate& b) noexcept
        {
            return PickHitBefore({ a._target->getGUID(), a._dist, a._priority }, { b._target->getGUID(), b._dist, b._priority });
        };
        const PickScreenBox rectBox
        {
            { to_F32(rect.x), to_F32(rect.y) },
            { to_F32(rect.x + rect.z), to_F32(rect.y + rect.w) }
        };

        const auto queueCandidate = [this, &snapshot, &viewport, &rectBox, &rectCandidateBefore]( RectCandidate candidate, const OBB& bounds )
        {
            PickScreenBox box;
            if ( !ProjectBounds( snapshot, viewport, bounds, box ) )
            {
                return;
            }

            candidate._sampleCount = RectSamplePoints( box, rectBox, Config::Selection::RECT_SAMPLE_CORNER_INSET, candidate._samples );
            if ( candidate._sampleCount == 0u )
            {
                return;
            }
            if ( _rectCandidates.size() < Config::Selection::MAX_RECT_CANDIDATES )
            {
                _rectCandidates.push_back( candidate );
                std::push_heap( _rectCandidates.begin(), _rectCandidates.end(), rectCandidateBefore );
            }
            else if ( rectCandidateBefore( candidate, _rectCandidates.front() ) )
            {
                std::pop_heap( _rectCandidates.begin(), _rectCandidates.end(), rectCandidateBefore );
                _rectCandidates.back() = candidate;
                std::push_heap( _rectCandidates.begin(), _rectCandidates.end(), rectCandidateBefore );
            }
        };

        if ( query._eligibility == PickEligibility::EDITOR )
        {
            for ( const EditorPickBox& box : query._editorBoxes )
            {
                RectCandidate candidate{};
                if ( ( !snapshot._isOrthoCamera && box._box.containsPoint( snapshot._eye ) ) ||
                     frustum.ContainsSphere( box._box.position(), box._box.size().length() * 0.5f ) == FrustumCollision::FRUSTUM_OUT )
                {
                    continue;
                }
                if ( AcceptedByFilter( query, *box._node, candidate._priority ) )
                {
                    candidate._node      = box._node;
                    candidate._target    = box._node;
                    candidate._editorBox = &box._box;
                    candidate._dist      = box._box.distance( snapshot._eye );
                    queueCandidate( candidate, box._box );
                }
            }
        }

        for (U8 t = 0u; t < to_U8(SceneNodeType::COUNT); ++t)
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
                SceneGraphNode* target = bounds != nullptr ? rectTarget(node, query, priority) : nullptr;
                if (target == nullptr)
                {
                    continue;
                }

                I8 planeCache = -1;
                if (frustum.ContainsSphere(bounds->getBoundingSphere(), planeCache) == FrustumCollision::FRUSTUM_OUT)
                {
                    continue;
                }

                RectCandidate candidate{};
                candidate._node     = node;
                candidate._target   = target;
                candidate._priority = priority;
                candidate._dist     = bounds->getBoundingSphere().getDistanceFromPoint( snapshot._eye );
                queueCandidate( candidate, bounds->getOBB() );
            }
        }

        _stats._candidates += to_U32(_rectCandidates.size());

        for (const RectCandidate& candidate : _rectCandidates)
        {
            for (U8 s = 0u; s < candidate._sampleCount; ++s)
            {
                Ray ray{};
                float2 range{};
                ScreenPickRay(snapshot, viewport, candidate._samples[s], ray, range);
                if ( candidate._editorBox != nullptr )
                {
                    const F32 distance = PickBoxDistance( *candidate._editorBox, GetIntersectionRay( ray ), range );
                    if ( distance != F32_MAX )
                    {
                        castRay( ray, range );
                        const float2 visible = VisiblePickRange( _rayHits, range, [this]( const SGNRayResult& hit )
                        {
                            return occludes( hit.sgnGUID );
                        } );
                        if ( distance <= visible.y )
                        {
                            hitsOut.push_back( { candidate._target->getGUID(), distance, candidate._priority } );
                            break;
                        }
                    }
                    continue;
                }
                castRay(ray, range);
                const I32 index = FirstVisibleHit(_rayHits,
                    [&](const SGNRayResult& hit)
                    {
                        return IsSelfOrDescendant(_sceneGraph.findNodeByGUID(hit.sgnGUID), candidate._node);
                    },
                    [&](const SGNRayResult& hit)
                    {
                        return occludes(hit.sgnGUID);
                    });
                if (index != -1)
                {
                    hitsOut.push_back({ candidate._target->getGUID(), _rayHits[index].dist, candidate._priority });
                    break;
                }
            }
        }

        DeduplicateAndSortPickHits(hitsOut);

        _stats._timeUS += Time::App::ElapsedMicroseconds() - startUS;
        return !hitsOut.empty();
    }
} // namespace Divide
