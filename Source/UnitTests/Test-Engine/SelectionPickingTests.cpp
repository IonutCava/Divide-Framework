// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Scenes/Headers/SelectionPickingCore.h"

namespace Divide
{
    namespace
    {
        SGNRayResult MakeHit(const I64 guid, const F32 dist, const bool inside, const bool collider)
        {
            return SGNRayResult{ guid, dist, inside, collider, nullptr };
        }

        const auto s_neverOccludes = [](const SGNRayResult&) noexcept { return false; };
        const auto s_alwaysOccludes = [](const SGNRayResult&) noexcept { return true; };
    } // namespace

    TEST_CASE( "Editor boxes respect camera clipping and collision occlusion", "[selection]" )
    {
        const OBB box( { 0.f, 0.f, 6.f }, { 1.f, 2.f, 3.f }, { WORLD_Z_AXIS, WORLD_Y_AXIS, WORLD_X_NEG_AXIS } );
        Ray ray{};
        ray._direction = WORLD_Z_AXIS;
        const IntersectionRay forward = GetIntersectionRay( ray );
        const float2 range{ 1.f, 10.f };
        vector<SGNRayResult> hits
        {
            MakeHit( 1, 2.f, true, true ),
            MakeHit( 2, 3.f, false, false ),
            MakeHit( 3, 5.f, false, true )
        };
        CHECK( PickBoxDistance( box, forward, VisiblePickRange( hits, range, s_alwaysOccludes ) ) == 5.f );
        hits.back().dist = 4.f;
        CHECK( PickBoxDistance( box, forward, VisiblePickRange( hits, range, s_alwaysOccludes ) ) == F32_MAX );
        CHECK( PickBoxDistance( box, forward, VisiblePickRange( hits, range, s_neverOccludes ) ) == 5.f );
        CHECK( PickBoxDistance( box, forward, { 8.f, 10.f } ) == F32_MAX );
        CHECK( PickBoxDistance( box, forward, { 1.f, 4.f } ) == F32_MAX );
        ray._origin = float4{ 0.f, 0.f, 6.f, 1.f };
        CHECK( PickBoxDistance( box, GetIntersectionRay( ray ), range ) == F32_MAX );
    }

    TEST_CASE("Rect pick samples the centre and inset corners of the clipped box", "[selection]")
    {
        const PickScreenBox box{ { 0.f, 0.f }, { 100.f, 100.f } };
        const PickScreenBox rect{ { 50.f, 0.f }, { 200.f, 100.f } };

        std::array<float2, 5> points{};
        const U8 count = RectSamplePoints(box, rect, 0.2f, points);

        CHECK(count == 5u);
        CHECK(points[0].x == Catch::Approx(75.f));
        CHECK(points[0].y == Catch::Approx(50.f));
        CHECK(points[1].x == Catch::Approx(55.f));
        CHECK(points[1].y == Catch::Approx(10.f));
        CHECK(points[3].x == Catch::Approx(95.f));
        CHECK(points[3].y == Catch::Approx(90.f));
    }

    TEST_CASE("Rect pick returns no samples when the box misses the rectangle", "[selection]")
    {
        const PickScreenBox box{ { 0.f, 0.f }, { 10.f, 10.f } };
        const PickScreenBox rect{ { 20.f, 20.f }, { 30.f, 30.f } };

        std::array<float2, 5> points{};
        CHECK(RectSamplePoints(box, rect, 0.15f, points) == 0u);
    }

    TEST_CASE("Rect pick sampling respects the output capacity", "[selection]")
    {
        const PickScreenBox box{ { 0.f, 0.f }, { 10.f, 10.f } };

        std::array<float2, 2> points{};
        CHECK(RectSamplePoints(box, box, 0.15f, points) == 2u);
        CHECK(points[0].x == Catch::Approx(5.f));
    }

    TEST_CASE("Visible hit skips hits that contain the ray origin", "[selection]")
    {
        const vector<SGNRayResult> hits{ MakeHit(1, 0.f, true, true), MakeHit(2, 5.f, false, true) };

        const I32 index = FirstVisibleHit(hits, [](const SGNRayResult& hit) { return hit.sgnGUID == 2; }, s_alwaysOccludes);
        CHECK(index == 1);
    }

    TEST_CASE("Visible hit: bounds fallbacks never occlude", "[selection]")
    {
        const vector<SGNRayResult> hits{ MakeHit(1, 2.f, false, false), MakeHit(2, 5.f, false, true) };

        const I32 index = FirstVisibleHit(hits, [](const SGNRayResult& hit) { return hit.sgnGUID == 2; }, s_alwaysOccludes);
        CHECK(index == 1);
    }

    TEST_CASE("Visible hit: a nearer collider blocks the target", "[selection]")
    {
        const vector<SGNRayResult> hits{ MakeHit(1, 2.f, false, true), MakeHit(2, 5.f, false, true) };

        const auto isTarget = [](const SGNRayResult& hit) { return hit.sgnGUID == 2; };
        CHECK(FirstVisibleHit(hits, isTarget, s_alwaysOccludes) == -1);
        CHECK(FirstVisibleHit(hits, isTarget, s_neverOccludes) == 1);
    }

    TEST_CASE("Best visible hit prefers priority over distance among unoccluded hits", "[selection]")
    {
        const vector<SGNRayResult> hits{ MakeHit(1, 2.f, false, false), MakeHit(2, 5.f, false, true), MakeHit(3, 8.f, false, false) };
        const auto evaluate = [](const SGNRayResult& hit, PickHit& pickOut)
        {
            pickOut = { hit.sgnGUID, hit.dist, hit.sgnGUID == 2 ? 10 : 0 };
            return true;
        };

        PickHit best{};
        REQUIRE(BestVisibleHit(hits, evaluate, s_alwaysOccludes, best));
        CHECK(best._guid == 2);
    }

    TEST_CASE("Best visible hit stops at the first occluding collider", "[selection]")
    {
        const vector<SGNRayResult> hits{ MakeHit(1, 2.f, false, true), MakeHit(2, 5.f, false, false) };
        const auto evaluate = [](const SGNRayResult& hit, PickHit& pickOut)
        {
            pickOut = { hit.sgnGUID, hit.dist, hit.sgnGUID == 2 ? 10 : 0 };
            return hit.sgnGUID == 2;
        };

        PickHit best{};
        CHECK_FALSE(BestVisibleHit(hits, evaluate, s_alwaysOccludes, best));
        CHECK(BestVisibleHit(hits, evaluate, s_neverOccludes, best));
        CHECK(best._guid == 2);
    }

    TEST_CASE("Hits coplanar with an occluder still count", "[selection]")
    {
        const vector<SGNRayResult> hits{ MakeHit(1, 3.f, false, true), MakeHit(2, 3.f, false, true), MakeHit(3, 4.f, false, false) };

        CHECK(FirstVisibleHit(hits, [](const SGNRayResult& hit) { return hit.sgnGUID == 2; }, s_alwaysOccludes) == 1);
        CHECK(FirstVisibleHit(hits, [](const SGNRayResult& hit) { return hit.sgnGUID == 3; }, s_alwaysOccludes) == -1);

        const auto evaluate = [](const SGNRayResult& hit, PickHit& pickOut)
        {
            pickOut = { hit.sgnGUID, hit.dist, hit.sgnGUID == 1 ? 0 : 10 };
            return true;
        };
        PickHit best{};
        REQUIRE(BestVisibleHit(hits, evaluate, s_alwaysOccludes, best));
        CHECK(best._guid == 2);
    }

    TEST_CASE("Pick hits order by priority, then distance, then GUID", "[selection]")
    {
        vector<PickHit> hits
        {
            PickHit{ 7, 3.f, 0 },
            PickHit{ 4, 1.f, 0 },
            PickHit{ 9, 9.f, 5 },
            PickHit{ 2, 1.f, 0 }
        };
        std::sort(hits.begin(), hits.end(), PickHitBefore);

        CHECK(hits[0]._guid == 9);
        CHECK(hits[1]._guid == 2);
        CHECK(hits[2]._guid == 4);
        CHECK(hits[3]._guid == 7);
    }

    TEST_CASE("DeduplicateAndSortPickHits keeps the best hit per GUID and orders survivors", "[selection]")
    {
        vector<PickHit> hits
        {
            PickHit{ 10, 8.f, 0 },
            PickHit{ 20, 4.f, 5 },
            PickHit{ 10, 2.f, 0 },
            PickHit{ 30, 1.f, 0 },
            PickHit{ 20, 9.f, 5 },
            PickHit{ 10, 5.f, 1 }
        };
        DeduplicateAndSortPickHits(hits);

        REQUIRE(hits.size() == 3u);
        CHECK(hits[0] == PickHit{ 20, 4.f, 5 });
        CHECK(hits[1] == PickHit{ 10, 5.f, 1 });
        CHECK(hits[2] == PickHit{ 30, 1.f, 0 });
    }
} // namespace Divide
