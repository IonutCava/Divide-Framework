

#include "Headers/DivideRecast.h"

namespace Divide::AI::Navigation {

constexpr U8 DT_TILECACHE_WALKABLE_AREA = 63;

namespace {
    /// Detour asks for random numbers from 0 to 1
    [[nodiscard]] F32 RandomUnit() {
        return Random<F32>(1.f);
    }
}

DivideRecast::DivideRecast()
    : _filter(std::make_unique<dtQueryFilter>())
    , _randomPointFilter(std::make_unique<dtQueryFilter>())
{
    _filter->setIncludeFlags(0xFFFF);  // Include all
    _filter->setExcludeFlags(0);       // Exclude none
    // Area flags for polygons to consider in search, and their cost
    // TODO have a way of configuring the filter
    _filter->setAreaCost(to_I32(SamplePolyAreas::SAMPLE_POLYAREA_GROUND), 1.0f);
    _filter->setAreaCost(DT_TILECACHE_WALKABLE_AREA, 1.0f);

    // Nobody can walk to a random point on blocked ground: the crowd leaves it out too
    _randomPointFilter->setExcludeFlags(to_U16(SamplePolyFlags::SAMPLE_POLYFLAGS_DISABLED));

    // Init path store. MaxVertex 0 means empty path slot
    for (I32 i = 0; i < MAX_PATHSLOT; i++) {
        _pathStore[i].MaxVertex = 0;
        _pathStore[i].Target = 0;
    }
}

PathErrorCode DivideRecast::FindPath(const NavigationMesh& navMesh,
                                     const float3& startPos,
                                     const float3& endPos,
                                     const U32 pathSlot,
                                     const I32 target) {

    const F32* pStartPos = &startPos[0];
    const F32* pEndPos = &endPos[0];
    const NavMeshSnapshotPtr snapshot = navMesh.getSnapshot();
    if (snapshot == nullptr) {
        return PathErrorCode::PATH_ERROR_NO_NEAREST_POLY_START;
    }
    const F32* extents = &snapshot->_extents[0];
    const dtNavMeshQuery& navQuery = *snapshot->_navQuery;

    dtPolyRef StartPoly;
    dtPolyRef EndPoly;
    dtPolyRef PolyPath[MAX_PATHPOLY];
    F32 StraightPath[MAX_PATHVERT * 3];
    F32 StartNearest[3];
    F32 EndNearest[3];
    I32 nPathCount = 0;
    I32 nVertCount = 0;

    dtStatus status = navQuery.findNearestPoly(pStartPos,
                                               extents,
                                               _filter.get(),
                                               &StartPoly,
                                               StartNearest);

    if (status & DT_FAILURE) {
        return PathErrorCode::PATH_ERROR_NO_NEAREST_POLY_START;
    }

    status = navQuery.findNearestPoly(pEndPos,
                                      extents,
                                      _filter.get(),
                                      &EndPoly,
                                      EndNearest);

    if (status & DT_FAILURE) {
        return PathErrorCode::PATH_ERROR_NO_NEAREST_POLY_END;
    }

    status = navQuery.findPath(StartPoly,
                               EndPoly,
                               StartNearest,
                               EndNearest,
                               _filter.get(),
                               PolyPath,
                               &nPathCount,
                               MAX_PATHPOLY);

    if (status & DT_FAILURE) {
        return PathErrorCode::PATH_ERROR_COULD_NOT_CREATE_PATH;
    }

    if (nPathCount == 0) {
        return PathErrorCode::PATH_ERROR_COULD_NOT_FIND_PATH;
    }

    status = navQuery.findStraightPath(StartNearest,
                                       EndNearest,
                                       PolyPath,
                                       nPathCount,
                                       StraightPath,
                                       nullptr,
                                       nullptr,
                                       &nVertCount,
                                       MAX_PATHVERT);

    if (status & DT_FAILURE) {
        return PathErrorCode::PATH_ERROR_NO_STRAIGHT_PATH_CREATE;
    }

    if (nVertCount == 0) {
        return PathErrorCode::PATH_ERROR_NO_STRAIGHT_PATH_FIND;
    }

    for (I32 nVert = 0, nIndex = 0; nVert < nVertCount; ++nVert) {
        _pathStore[pathSlot].PosX[nVert] = StraightPath[nIndex++];
        _pathStore[pathSlot].PosY[nVert] = StraightPath[nIndex++];
        _pathStore[pathSlot].PosZ[nVert] = StraightPath[nIndex++];
    }

    _pathStore[pathSlot].MaxVertex = nVertCount;
    _pathStore[pathSlot].Target = target;

    return PathErrorCode::PATH_ERROR_NONE;
}

vector<float3 > DivideRecast::getPath(const I32 pathSlot) {
    vector<float3 > result;
    if (!IS_IN_RANGE_INCLUSIVE(pathSlot, 0, MAX_PATHSLOT - 1) ||
        _pathStore[pathSlot].MaxVertex <= 0) {

        return result;
    }

    PATHDATA& path = _pathStore[pathSlot];
    result.reserve(path.MaxVertex);

    for (I32 i = 0; i < path.MaxVertex; ++i) {
        result.emplace_back(path.PosX[i], path.PosY[i], path.PosZ[i]);
    }

    return result;
}

I32 DivideRecast::getTarget (const I32 pathSlot) noexcept {
    if (pathSlot < 0 || pathSlot >= MAX_PATHSLOT) {
        return 0;
    }

    return _pathStore[pathSlot].Target;
}

bool DivideRecast::getRandomNavMeshPoint(const NavigationMesh& navMesh, float3& resultPt) const
{
    const NavMeshSnapshotPtr snapshot = navMesh.getSnapshot();
    return snapshot != nullptr && getRandomNavMeshPoint(*snapshot, resultPt);
}

bool DivideRecast::getRandomNavMeshPoint(const NavMeshSnapshot& snapshot, float3& resultPt) const
{
    if (snapshot._navQuery->getAttachedNavMesh() != nullptr) {
        dtPolyRef resultPoly = 0;
        const dtStatus status = snapshot._navQuery->findRandomPoint(_randomPointFilter.get(),
                                                                    RandomUnit,
                                                                    &resultPoly,
                                                                    resultPt._v);

        return !(status & DT_FAILURE);
    }

    return false;
}

bool DivideRecast::getRandomPointAroundCircle(const NavigationMesh& navMesh,
                                              const float3& centerPosition,
                                              const F32 radius,
                                              const float3& extents,
                                              float3& resultPt,
                                              const U8 maxIters) const {

    const NavMeshSnapshotPtr snapshot = navMesh.getSnapshot();
    return snapshot != nullptr && getRandomPointAroundCircle(*snapshot,      //snapshot
                                                             centerPosition, //centerPosition
                                                             radius,         //radius
                                                             extents,        //extents
                                                             resultPt,       //resultPt
                                                             maxIters);      //maxIters
}

bool DivideRecast::getRandomPointAroundCircle(const NavMeshSnapshot& snapshot,
                                              const float3& centerPosition,
                                              const F32 radius,
                                              const float3& extents,
                                              float3& resultPt,
                                              const U8 maxIters) const {

    const dtNavMeshQuery& query = *snapshot._navQuery;

    if (query.getAttachedNavMesh() != nullptr) {
        const F32 radiusSq = radius * radius;

        dtPolyRef resultPoly = 0;
        const bool pointOnPolyMesh = findNearestPoly(snapshot,
                                                     *_randomPointFilter,
                                                     centerPosition,
                                                     extents,
                                                     resultPt,
                                                     resultPoly);
        // The search succeeds without a polygon when there is none in reach
        if (pointOnPolyMesh && resultPoly != 0) {
            for (U8 i = 0; i < maxIters; ++i) {
                const dtStatus status = query.findRandomPointAroundCircle(resultPoly,
                                                                          centerPosition._v,
                                                                          radius,
                                                                          _randomPointFilter.get(),
                                                                          RandomUnit,
                                                                          &resultPoly,
                                                                          resultPt._v);
                if (dtStatusSucceed(status) && centerPosition.distanceSquared(resultPt) <= radiusSq) {
                    return true;
                }
            }
        }
    }

    return false;
}

bool DivideRecast::findNearestPointOnNavmesh(const NavigationMesh& navMesh,
                                             const float3& position,
                                             const float3& extents,
                                             const F32 delta,
                                             float3& resultPt,
                                             dtPolyRef& resultPoly) const {
    const NavMeshSnapshotPtr snapshot = navMesh.getSnapshot();
    if (snapshot == nullptr) {
        return false;
    }

    const F32 distanceSq = delta * delta;

    bool pointOnPolyMesh = findNearestPoly(*snapshot,
                                           *_filter,
                                           position,
                                           extents,
                                           resultPt,
                                           resultPoly);

    if (pointOnPolyMesh) {
        const F32 distSQ = float3(position.x, 0.0f, position.z).distanceSquared(float3(resultPt.x, 0.0f, resultPt.z));
        bool pointIsInRange = distSQ <= distanceSq && abs(position.y - resultPt.y) < extents.y; 

        if (!pointIsInRange) {
            pointOnPolyMesh = findNearestPoly(*snapshot,
                                              *_filter,
                                              position,
                                              snapshot->_extents,
                                              resultPt,
                                              resultPoly);
            if (pointOnPolyMesh) {
                const F32 distance = position.distanceSquared(resultPt);
                pointIsInRange = distance <= distanceSq;
            }
        }
        return pointIsInRange;
    }

    return false;
}

bool DivideRecast::findNearestPolyOnNavmesh(const NavigationMesh& navMesh,
                                            const float3& position,
                                            const float3& extents,
                                            float3& resultPt,
                                            dtPolyRef& resultPoly) const
{
    resultPt.reset();

    const NavMeshSnapshotPtr snapshot = navMesh.getSnapshot();
    return snapshot != nullptr && findNearestPoly(*snapshot, *_filter, position, extents, resultPt, resultPoly);
}

bool DivideRecast::findNearestPoly(const NavMeshSnapshot& snapshot,
                                   const dtQueryFilter& filter,
                                   const float3& position,
                                   const float3& extents,
                                   float3& resultPt,
                                   dtPolyRef& resultPoly) const
{
    resultPt.reset();

    if (snapshot._navQuery->getAttachedNavMesh() != nullptr) {
        const dtStatus status = snapshot._navQuery->findNearestPoly(position._v,
                                                                    extents._v,
                                                                    &filter,
                                                                    &resultPoly,
                                                                    resultPt._v);

        return !(status & DT_FAILURE);
    }

    return false;
}

}  // namespace Divide::AI::Navigation
