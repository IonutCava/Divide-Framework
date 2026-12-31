// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"
#include "Physics/None/Headers/None.h"
#include "ECS/Components/Headers/CharacterControllerComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Graphs/Headers/SceneNodeFwd.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/Ray.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
#include "Scenes/Headers/SceneState.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"
#include "UnitTests/Test-Engine/BoxTestNode.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

namespace Divide
{
    namespace
    {
        class RecordingPhysics final : public PhysicsAPIWrapper
        {
        public:
            explicit RecordingPhysics(PlatformContext& context) : PhysicsAPIWrapper(context) {}
            using PhysicsAPIWrapper::fixedUpdate;

            U64 _stepUS = 0u;
            U64 _writeBackUS = 0u;
            U32 _steps = 0u;

            PhysicsBodyCounts bodyCounts() const override { return {}; }
            ErrorCode initPhysicsAPI(F32) override { return ErrorCode::NO_ERR; }
            bool closePhysicsAPI() override { return true; }
            void idle() override {}
            bool initPhysicsScene(Scene&) override { return true; }
            bool destroyPhysicsScene(const Scene&) override { return true; }
            void applySceneSettings(const PhysicsSceneSettings&) override {}
            void frameStartedInternal(U64 stepUS) override { _stepUS = stepUS; ++_steps; }
            void frameEndedInternal(U64 stepUS) override { _writeBackUS = stepUS; }
            PhysicsAsset* createRigidActor(SceneGraphNode*, RigidBodyComponent&) override { return nullptr; }
            bool supportsRigidActor(const SceneGraphNode*) const override { return false; }
            PhysicsQueryStatus intersect(const Ray&, float2, vector<SGNRayResult>&, PhysicsRayQueryScratch&, PhysicsQueryScope) const override { return PhysicsQueryStatus::UNAVAILABLE; }
        };
    }

    TEST_CASE( "Physics steps consume the quantized simulated tick once", "[physics]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        RecordingPhysics physics{ context };

        const U64 simulatedStepUS = SimulatedTickMicroseconds( 100000u, 0.5f );
        REQUIRE( simulatedStepUS == 50000u );
        physics.fixedUpdate( simulatedStepUS );
        CHECK( physics._steps == 1u );
        CHECK( physics._stepUS == 50000u );
        CHECK( physics._writeBackUS == 50000u );

        physics.fixedUpdate( SimulatedTickMicroseconds( 0u, 1.f ) );
        physics.fixedUpdate( SimulatedTickMicroseconds( 100000u, 0.f ) );
        physics.fixedUpdate( SimulatedTickMicroseconds( 1u, 0.1f ) );
        CHECK( physics._steps == 1u );
    }

    TEST_CASE( "Jolt backend destruction explicitly closes the API", "[physics][jolt][lifecycle]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };

        {
            PhysicsJolt jolt{ context };
            REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
            REQUIRE( JPH::Factory::sInstance != nullptr );
            CHECK( jolt.closePhysicsAPI() );
            CHECK( jolt.closePhysicsAPI() );
        }
        CHECK( JPH::Factory::sInstance == nullptr );

        {
            PhysicsJolt jolt{ context };
            REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
            REQUIRE( JPH::Factory::sInstance != nullptr );
        }
        CHECK( JPH::Factory::sInstance == nullptr );
    }

    TEST_CASE( "Jolt raycasts hit sphere shapes rather than their broad-phase bounds", "[physics][jolt][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };

        Ray ray{};
        ray._origin = float4{ -3.f, 0.f, 0.f, 1.f };
        ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
        RayResult result{};
        PhysicsRayQueryScratch scratch;
        REQUIRE(PhysicsJoltRayTestAccess::intersectSphere(jolt, float3{ 0.f, 0.f, 0.f }, 1.f, ray, float2{ 0.f, 10.f }, scratch, result));
        REQUIRE(result.hit);
        CHECK(result.dist == Catch::Approx(2.f));
        CHECK_FALSE(result.inside);
        CHECK(jolt.bodyCounts()._bodies == 0u);

        ray._direction = float4{ 0.0001f, 0.f, 0.f, 0.f };
        REQUIRE(PhysicsJoltRayTestAccess::intersectSphere(jolt, float3{ 0.f, 0.f, 0.f }, 1.f, ray, float2{ 0.f, 50000.f }, scratch, result));
        REQUIRE(result.hit);
        CHECK(result.dist == Catch::Approx(20000.f));

        ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
        REQUIRE(PhysicsJoltRayTestAccess::intersectSphere(jolt, float3{ 0.f, 0.f, 0.f }, 1.f, ray, float2{ 2.5f, 10.f }, scratch, result));
        REQUIRE(result.hit);
        CHECK(result.dist == Catch::Approx(2.5f));
        CHECK_FALSE(result.inside);

        ray._origin = float4{ 0.f, 0.f, 0.f, 1.f };
        REQUIRE(PhysicsJoltRayTestAccess::intersectSphere(jolt, float3{ 0.f, 0.f, 0.f }, 1.f, ray, float2{ 0.25f, 10.f }, scratch, result));
        REQUIRE(result.hit);
        CHECK(result.dist == Catch::Approx(0.25f));
        CHECK(result.inside);

        ray._origin = float4{ -3.f, 0.9f, 0.9f, 1.f };
        REQUIRE(PhysicsJoltRayTestAccess::intersectSphere(jolt, float3{ 0.f, 0.f, 0.f }, 1.f, ray, float2{ 0.f, 10.f }, scratch, result));
        CHECK_FALSE(result.hit);

        ray._origin.x = std::numeric_limits<F32>::quiet_NaN();
        REQUIRE(PhysicsJoltRayTestAccess::intersectSphere(jolt, float3{ 0.f, 0.f, 0.f }, 1.f, ray, float2{ 0.f, 10.f }, scratch, result));
        CHECK_FALSE(result.hit);
        CHECK(jolt.bodyCounts()._bodies == 0u);
    }

    TEST_CASE( "A transformed static mesh collider uses only its selected partition", "[physics][jolt][mesh]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };

        Ray ray{};
        F32 restingHeight = 0.f;
        ray._origin = { 11.2f, 9.f, 11.f, 1.f };
        ray._direction = { 0.f, -1.f, 0.f, 0.f };
        RayResult result{};
        REQUIRE(PhysicsJoltRayTestAccess::intersectPartitionedMesh(jolt, ray, result, restingHeight));
        REQUIRE(result.hit);
        CHECK(result.dist == Catch::Approx(5.f));

        CHECK(restingHeight == Catch::Approx(4.25f).margin(0.05f));

        ray._origin = { 14.5f, 9.f, 12.8f, 1.f };
        REQUIRE(PhysicsJoltRayTestAccess::intersectPartitionedMesh(jolt, ray, result, restingHeight));
        CHECK_FALSE(result.hit);
        CHECK(restingHeight < 4.f);
    }

    TEST_CASE( "A transformed convex hull fills concavities and uses only its selected partition", "[physics][jolt][mesh]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };

        Ray gapRay{};
        gapRay._origin = { 10.f, 8.f, 10.f, 1.f };
        gapRay._direction = { 0.f, -1.f, 0.f, 0.f };

        Ray otherPartitionRay{};
        otherPartitionRay._origin = { -7.f, 8.f, 10.f, 1.f };
        otherPartitionRay._direction = { 0.f, -1.f, 0.f, 0.f };

        RayResult hullGap{};
        RayResult hullOtherPartition{};
        RayResult meshGap{};
        REQUIRE(PhysicsJoltRayTestAccess::queryPartitionedConvexHull(jolt, gapRay, otherPartitionRay,
                                                                      hullGap, hullOtherPartition, meshGap));
        CHECK(hullGap.hit);
        CHECK_FALSE(hullOtherPartition.hit);
        CHECK_FALSE(meshGap.hit);
        CHECK(jolt.bodyCounts()._bodies == 0u);
    }

    TEST_CASE( "Convex hull cooking rejects degenerate and malformed geometry", "[physics][jolt][mesh]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };

        CHECK(PhysicsJoltRayTestAccess::rejectsDegenerateConvexHull(jolt));
        CHECK(PhysicsJoltRayTestAccess::rejectsMalformedConvexHullIndices(jolt));
    }

    TEST_CASE( "Jolt ray scratch keeps capacity across queries and never truncates hits", "[physics][jolt][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };

        const auto spheres = [](const size_t count)
        {
            vector<float3> centers;
            for (size_t i = 0u; i < count; ++i)
            {
                centers.push_back(float3{ 3.f * to_F32(i), 0.f, 0.f });
            }
            return centers;
        };

        Ray ray{};
        ray._origin = float4{ -3.f, 0.f, 0.f, 1.f };
        ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
        PhysicsRayQueryScratch scratch;
        vector<SGNRayResult> hits;
        // Jolt reports hits in broad-phase order, which is not part of the contract
        const auto sortBySphere = [](vector<SGNRayResult>& results)
        {
            std::sort(results.begin(), results.end(), [](const SGNRayResult& a, const SGNRayResult& b) { return a.sgnGUID < b.sgnGUID; });
        };

        SECTION( "Every hit is reported and a larger query grows past the previous high-water mark" )
        {
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(8u), 1.f, ray, float2{ 0.f, 100.f }, scratch, hits));
            REQUIRE(hits.size() == 8u);
            sortBySphere(hits);
            for (size_t i = 0u; i < hits.size(); ++i)
            {
                CHECK(hits[i].sgnGUID == to_I64(i));
                CHECK(hits[i].dist == Catch::Approx(2.f + 3.f * to_F32(i)));
                CHECK_FALSE(hits[i].inside);
            }
            const auto warmed = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            CHECK(warmed._rayHitCount == 8u);
            CHECK(warmed._rayHitCapacity >= 8u);

            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(3u), 1.f, ray, float2{ 0.f, 100.f }, scratch, hits));
            CHECK(hits.size() == 3u);
            const auto reused = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            CHECK(reused._rayHitCount == 3u);
            CHECK(reused._rayHitData == warmed._rayHitData);
            CHECK(reused._rayHitCapacity == warmed._rayHitCapacity);

            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(40u), 1.f, ray, float2{ 0.f, 1000.f }, scratch, hits));
            CHECK(hits.size() == 40u);
            const auto grown = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            CHECK(grown._rayHitCount == 40u);
            CHECK(grown._rayHitCapacity >= 40u);
        }

        SECTION( "Miss, invalid and unavailable queries clear sizes but keep capacity" )
        {
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(8u), 1.f, ray, float2{ 0.f, 100.f }, scratch, hits));
            const auto warmed = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            REQUIRE(warmed._rayHitCount == 8u);

            ray._origin = float4{ -3.f, 5.f, 0.f, 1.f };
            hits.push_back({ 42, 1.f, false, false, "stale" });
            CHECK(jolt.intersect(ray, float2{ 0.f, 100.f }, hits, scratch) == PhysicsQueryStatus::EXECUTED);
            CHECK(hits.empty());
            auto stats = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            CHECK(stats._rayHitCount == 0u);
            CHECK(stats._rayHitData == warmed._rayHitData);
            CHECK(stats._rayHitCapacity == warmed._rayHitCapacity);

            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(8u), 1.f, ray, float2{ 0.f, 100.f }, scratch, hits));
            ray._origin = float4{ 0.f, 0.f, 0.f, 1.f };
            ray._direction = float4{ 0.f, 0.f, 0.f, 0.f };
            CHECK(jolt.intersect(ray, float2{ 0.f, 100.f }, hits, scratch) == PhysicsQueryStatus::EXECUTED);
            stats = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            CHECK(stats._rayHitCount == 0u);
            CHECK(stats._rayHitData == warmed._rayHitData);

            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(8u), 1.f, Ray{ float4{ -3.f, 0.f, 0.f, 1.f }, float4{ 1.f, 0.f, 0.f, 0.f } }, float2{ 0.f, 100.f }, scratch, hits));
            REQUIRE(jolt.closePhysicsAPI());
            hits.push_back({ 42, 1.f, false, false, "stale" });
            CHECK(jolt.intersect(ray, float2{ 0.f, 100.f }, hits, scratch) == PhysicsQueryStatus::UNAVAILABLE);
            CHECK(hits.empty());
            stats = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            CHECK(stats._rayHitCount == 0u);
            CHECK(stats._originBodyCount == 0u);
            CHECK(stats._rayHitData == warmed._rayHitData);

            REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
            ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(4u), 1.f, ray, float2{ 0.f, 100.f }, scratch, hits));
            CHECK(hits.size() == 4u);
            CHECK(PhysicsJoltRayTestAccess::scratchStats(jolt, scratch)._rayHitData == warmed._rayHitData);
        }

        SECTION( "Origin bodies are rebuilt for every query" )
        {
            ray._origin = float4{ 0.f, 0.f, 0.f, 1.f };
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(1u), 1.f, ray, float2{ 0.25f, 10.f }, scratch, hits));
            REQUIRE(hits.size() == 1u);
            CHECK(hits[0].inside);
            CHECK(hits[0].dist == Catch::Approx(0.25f));
            CHECK(PhysicsJoltRayTestAccess::scratchStats(jolt, scratch)._originBodyCount == 1u);

            // The interval starts inside the sphere but the original origin is outside it
            ray._origin = float4{ -3.f, 0.f, 0.f, 1.f };
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(1u), 1.f, ray, float2{ 2.5f, 10.f }, scratch, hits));
            REQUIRE(hits.size() == 1u);
            CHECK_FALSE(hits[0].inside);
            CHECK(hits[0].dist == Catch::Approx(2.5f));
            CHECK(PhysicsJoltRayTestAccess::scratchStats(jolt, scratch)._originBodyCount == 0u);
        }

        SECTION( "Independent scratch objects interleave without sharing buffers" )
        {
            PhysicsRayQueryScratch other;
            vector<SGNRayResult> otherHits;
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(6u), 1.f, ray, float2{ 0.f, 100.f }, scratch, hits));
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, spheres(2u), 1.f, ray, float2{ 0.f, 100.f }, other, otherHits));
            const auto first = PhysicsJoltRayTestAccess::scratchStats(jolt, scratch);
            const auto second = PhysicsJoltRayTestAccess::scratchStats(jolt, other);
            CHECK(first._rayHitData != second._rayHitData);
            CHECK(first._rayHitCount == 6u);
            CHECK(second._rayHitCount == 2u);
            CHECK(hits.size() == 6u);
            CHECK(otherHits.size() == 2u);
        }
    }

    TEST_CASE( "Ray scratch outlives the backend that filled it", "[physics][jolt][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };

        Ray ray{};
        ray._origin = float4{ -3.f, 0.f, 0.f, 1.f };
        ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
        PhysicsRayQueryScratch scratch;
        vector<SGNRayResult> hits;
        {
            PhysicsJolt jolt{ context };
            REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
            REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(jolt, { float3{ 0.f, 0.f, 0.f } }, 1.f, ray, float2{ 0.f, 10.f }, scratch, hits));
            REQUIRE(hits.size() == 1u);
            CHECK(jolt.closePhysicsAPI());
        }

        PhysicsJolt next{ context };
        REQUIRE(next.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(next.closePhysicsAPI()); };
        REQUIRE(PhysicsJoltRayTestAccess::intersectSpheres(next, { float3{ 0.f, 0.f, 0.f } }, 1.f, ray, float2{ 0.f, 10.f }, scratch, hits));
        REQUIRE(hits.size() == 1u);
        CHECK(hits[0].dist == Catch::Approx(2.f));
    }

    TEST_CASE( "Unavailable physics differs from an executed empty ray query", "[physics][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        vector<SGNRayResult> hits;
        PhysicsRayQueryScratch scratch;
        const Ray ray{};
        PhysicsNone none{ context };
        hits.push_back({ 42, 1.f, false, false, "stale" });
        CHECK(none.intersect(ray, float2{0.f, 10.f}, hits, scratch) == PhysicsQueryStatus::UNAVAILABLE);
        CHECK(hits.empty());
        CHECK( none.castClosest( {} )._status == PhysicsQueryStatus::UNAVAILABLE );

        PhysicsJolt jolt{ context };
        hits.push_back({ 42, 1.f, false, false, "stale" });
        CHECK(jolt.intersect(ray, float2{0.f, 10.f}, hits, scratch) == PhysicsQueryStatus::UNAVAILABLE);
        CHECK(hits.empty());
        CHECK( jolt.castClosest( {} )._status == PhysicsQueryStatus::UNAVAILABLE );
        REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };
        hits.push_back({ 42, 1.f, false, false, "stale" });
        CHECK(jolt.intersect(ray, float2{0.f, 10.f}, hits, scratch) == PhysicsQueryStatus::EXECUTED);
        CHECK(hits.empty());
        hits.push_back({ 42, 1.f, false, false, "stale" });
        CHECK(jolt.intersect(ray, float2{10.f, 0.f}, hits, scratch) == PhysicsQueryStatus::EXECUTED);
        CHECK(hits.empty());
    }

    namespace
    {
        /// A unit box with a scene node and a body in the world
        class CastTarget
        {
        public:
            CastTarget( PhysicsJolt& jolt,
                        const float3& position,
                        const PhysicsGroup group,
                        const Angle::DEGREES_F yaw = Angle::DEGREES_F{ 0.f } )
                : _box( jolt.context() )
            {
                _box.node().get<TransformComponent>()->setPosition( position );
                _box.node().get<TransformComponent>()->setRotationY( yaw );
                _box.body().physicsCollisionGroup( group );
                _asset.reset( jolt.createRigidActor( &_box.node(), _box.body() ) );
                REQUIRE( _asset != nullptr );
            }

            [[nodiscard]] I64 guid() const { return _box.node().getGUID(); }

        private:
            BoxTestNode _box;
            std::unique_ptr<PhysicsAsset> _asset;
        };

        /// A closed triangle mesh of a 2 m cube around the world origin with a scene node and a body in the world
        class CastMeshTarget
        {
        public:
            explicit CastMeshTarget( PhysicsJolt& jolt )
                : _mesh( jolt.context(), CollisionGeometry{ ._bounds     = BoundingBox{ float3{ -1.f }, float3{ 1.f } },
                                                            ._vertices   = &_vertices,
                                                            ._indices    = &_indices,
                                                            ._indexCount = _indices.size(),
                                                            ._shape      = CollisionShape::MESH } )
            {
                _mesh.body().physicsCollisionGroup( PhysicsGroup::GROUP_STATIC );
                _mesh.body().staticSubmeshCollider( StaticSubmeshCollider::TRIANGLE_MESH );
                const ResourcePath cacheLocation    = Paths::g_collisionMeshCacheLocation;
                Paths::g_collisionMeshCacheLocation = ResourcePath{};
                _asset.reset( jolt.createRigidActor( &_mesh.node(), _mesh.body() ) );
                Paths::g_collisionMeshCacheLocation = cacheLocation;
                REQUIRE( _asset != nullptr );
            }

            [[nodiscard]] I64 guid() const { return _mesh.node().getGUID(); }

        private:
            const vector<VertexBuffer::Vertex> _vertices
            {
                { ._position = { -1.f, -1.f, -1.f } },
                { ._position = {  1.f, -1.f, -1.f } },
                { ._position = {  1.f, -1.f,  1.f } },
                { ._position = { -1.f, -1.f,  1.f } },
                { ._position = { -1.f,  1.f, -1.f } },
                { ._position = {  1.f,  1.f, -1.f } },
                { ._position = {  1.f,  1.f,  1.f } },
                { ._position = { -1.f,  1.f,  1.f } }
            };
            const vector<U32> _indices
            {
                4u, 6u, 5u, 4u, 7u, 6u, 0u, 1u, 2u, 0u, 2u, 3u,
                0u, 5u, 1u, 0u, 4u, 5u, 3u, 2u, 6u, 3u, 6u, 7u,
                0u, 3u, 7u, 0u, 7u, 4u, 1u, 5u, 6u, 1u, 6u, 2u
            };
            BoxTestNode _mesh;
            std::unique_ptr<PhysicsAsset> _asset;
        };

        [[nodiscard]] PhysicsCast CastAlongX( const float3& origin, const float2 range, const F32 radius )
        {
            PhysicsCast query{};
            query._ray._origin    = float4{ origin, 1.f };
            query._ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
            query._range          = range;
            query._radius         = radius;
            return query;
        }

        [[nodiscard]] PhysicsCastHit RequireCastHit( const PhysicsJolt& jolt, const PhysicsCast& query )
        {
            const PhysicsCastResult result = jolt.castClosest( query );
            REQUIRE( result._status == PhysicsQueryStatus::EXECUTED );
            REQUIRE( result._hit.has_value() );
            return *result._hit;
        }
    }

    TEST_CASE( "A closest cast returns the nearest node that its filter accepts", "[physics][jolt][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
        SCOPE_EXIT { CHECK( jolt.closePhysicsAPI() ); };

        // Added out of order, with a box in front that has no scene node
        const CastTarget dynamicBox( jolt, { 9.f, 0.f, 0.f }, PhysicsGroup::GROUP_DYNAMIC );
        const CastTarget staticBox( jolt, { 3.f, 0.f, 0.f }, PhysicsGroup::GROUP_STATIC );
        const CastTarget kinematicBox( jolt, { 6.f, 0.f, 0.f }, PhysicsGroup::GROUP_KINEMATIC );
        PhysicsJoltRayTestAccess::CharacterProbeBox nodelessBox{};
        nodelessBox._center = { 1.5f, 0.f, 0.f };
        PhysicsJoltRayTestAccess::CharacterRigSetup character{};
        character._start = { 12.f, -0.9f, 0.f };
        const PhysicsJoltRayTestAccess::CharacterRig rig( jolt, { nodelessBox }, { character } );

        for ( const F32 radius : { 0.f, 0.25f } )
        {
            CAPTURE( radius );
            PhysicsCast query = CastAlongX( {}, { 0.f, 20.f }, radius );
            const PhysicsCastHit nearest = RequireCastHit( jolt, query );
            CHECK( nearest._nodeGUID == staticBox.guid() );
            CHECK( nearest._distance == Catch::Approx( 2.5f - radius ).margin( 0.01f ) );
            CHECK( nearest._position.x == Catch::Approx( 2.5f ).margin( 0.01f ) );
            CHECK( nearest._position.y == Catch::Approx( 0.f ).margin( 0.01f ) );
            CHECK( nearest._normal.x == Catch::Approx( -1.f ).margin( 0.01f ) );

            const I64 ignored   = staticBox.guid();
            query._ignoredNodes = std::span<const I64>{ &ignored, 1u };
            const PhysicsCastHit behindIgnored = RequireCastHit( jolt, query );
            CHECK( behindIgnored._nodeGUID == kinematicBox.guid() );
            CHECK( behindIgnored._distance == Catch::Approx( 5.5f - radius ).margin( 0.01f ) );

            query._ignoredNodes  = {};
            query._includeStatic = false;
            CHECK( RequireCastHit( jolt, query )._nodeGUID == kinematicBox.guid() );
            query._includeKinematic = false;
            CHECK( RequireCastHit( jolt, query )._nodeGUID == dynamicBox.guid() );
            query._includeDynamic = false;
            CHECK( RequireCastHit( jolt, query )._nodeGUID == rig.nodeGUID() );

            query._includeCharacters = false;
            const PhysicsCastResult none = jolt.castClosest( query );
            CHECK( none._status == PhysicsQueryStatus::EXECUTED );
            CHECK_FALSE( none._hit.has_value() );
        }
    }

    TEST_CASE( "A closest cast covers its range and sphere only", "[physics][jolt][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
        SCOPE_EXIT { CHECK( jolt.closePhysicsAPI() ); };

        const CastTarget first( jolt, { 3.f, 0.f, 0.f }, PhysicsGroup::GROUP_STATIC );
        const CastTarget second( jolt, { 6.f, 0.f, 0.f }, PhysicsGroup::GROUP_STATIC );

        SECTION( "A range that starts in a body hits it there, and skips it only around the ray's origin" )
        {
            for ( const F32 radius : { 0.f, 0.25f } )
            {
                CAPTURE( radius );
                PhysicsCast query = CastAlongX( { 3.f, 0.f, 0.f }, { 0.25f, 20.f }, radius );
                const PhysicsCastHit around = RequireCastHit( jolt, query );
                CHECK( around._nodeGUID == first.guid() );
                CHECK( around._distance == 0.25f );
                query._skipAroundOrigin = true;
                const PhysicsCastHit next = RequireCastHit( jolt, query );
                CHECK( next._nodeGUID == second.guid() );
                CHECK( next._distance == Catch::Approx( 2.5f - radius ).margin( 0.01f ) );

                query = CastAlongX( {}, { 3.f, 20.f }, radius );
                query._skipAroundOrigin = true;
                const PhysicsCastHit outside = RequireCastHit( jolt, query );
                CHECK( outside._nodeGUID == first.guid() );
                CHECK( outside._distance == 3.f );
            }
            CHECK( RequireCastHit( jolt, CastAlongX( { 3.f, 0.f, 0.f }, { 0.f, 20.f }, 0.f ) )._normal == float3{} );
        }

        SECTION( "A sphere that starts inside a box touches its closest face" )
        {
            const PhysicsCast query       = CastAlongX( { 3.f, 0.f, 0.f }, { 0.25f, 20.f }, 0.25f );
            const PhysicsCastHit embedded = RequireCastHit( jolt, query );
            CHECK( embedded._nodeGUID == first.guid() );
            CHECK( embedded._position.x == Catch::Approx( 3.5f ).margin( 0.01f ) );
            CHECK( embedded._position.y == Catch::Approx( 0.f ).margin( 0.02f ) );
            CHECK( embedded._position.z == Catch::Approx( 0.f ).margin( 0.02f ) );
            CHECK( embedded._normal.x == Catch::Approx( 1.f ).margin( 0.01f ) );
        }

        SECTION( "A ray's normal comes from the pose of the nearest body" )
        {
            const CastTarget behind( jolt, { 6.f, 0.f, 5.f }, PhysicsGroup::GROUP_STATIC );
            const CastTarget turned( jolt, { 3.f, 0.f, 5.f }, PhysicsGroup::GROUP_STATIC, Angle::DEGREES_F{ 30.f } );
            const PhysicsCastHit face = RequireCastHit( jolt, CastAlongX( { 0.f, 0.f, 5.f }, { 0.f, 20.f }, 0.f ) );
            CHECK( face._nodeGUID == turned.guid() );
            CHECK( face._position.x == Catch::Approx( 2.4226f ).margin( 0.01f ) );
            CHECK( face._normal.x == Catch::Approx( -0.866f ).margin( 0.01f ) );
            CHECK( std::abs( face._normal.z ) == Catch::Approx( 0.5f ).margin( 0.01f ) );
        }

        SECTION( "A sphere touches what a ray passes beside" )
        {
            const float3 beside{ 0.f, 0.f, 0.6f };
            CHECK_FALSE( jolt.castClosest( CastAlongX( beside, { 0.f, 20.f }, 0.f ) )._hit.has_value() );
            const PhysicsCastHit edge = RequireCastHit( jolt, CastAlongX( beside, { 0.f, 20.f }, 0.25f ) );
            CHECK( edge._nodeGUID == first.guid() );
            CHECK( edge._position.z == Catch::Approx( 0.5f ).margin( 0.02f ) );
            CHECK( edge._normal.z > 0.3f );
        }

        SECTION( "A body past the range and malformed casts hit nothing" )
        {
            CHECK_FALSE( jolt.castClosest( CastAlongX( {}, { 0.f, 2.f }, 0.25f ) )._hit.has_value() );
            CHECK_FALSE( jolt.castClosest( CastAlongX( {}, { 20.f, 0.f }, 0.f ) )._hit.has_value() );
            CHECK_FALSE( jolt.castClosest( CastAlongX( {}, { 0.f, 20.f }, -1.f ) )._hit.has_value() );
            PhysicsCast query     = CastAlongX( {}, { 0.f, 20.f }, 0.25f );
            query._ray._direction = float4{ 0.f, 0.f, 0.f, 0.f };
            CHECK_FALSE( jolt.castClosest( query )._hit.has_value() );
        }
    }

    TEST_CASE( "A sphere cast hits a mesh it leaves only where it starts in contact", "[physics][jolt][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
        SCOPE_EXIT { CHECK( jolt.closePhysicsAPI() ); };

        const CastMeshTarget mesh( jolt );

        const PhysicsCast    leaving  = CastAlongX( { 1.25f, 0.3f, -0.3f }, { 0.f, 20.f }, 0.5f );
        const PhysicsCastHit touching = RequireCastHit( jolt, leaving );
        CHECK( touching._nodeGUID == mesh.guid() );
        CHECK( touching._distance == 0.f );
        CHECK( touching._position.x == Catch::Approx( 1.f ).margin( 0.01f ) );
        CHECK( touching._position.y == Catch::Approx( 0.3f ).margin( 0.01f ) );
        CHECK( touching._normal.x == Catch::Approx( 1.f ).margin( 0.01f ) );

        CHECK_FALSE( jolt.castClosest( CastAlongX( { 0.f, 0.3f, -0.3f }, { 0.f, 20.f }, 0.25f ) )._hit.has_value() );
        CHECK_FALSE( jolt.castClosest( CastAlongX( { 1.75f, 0.3f, -0.3f }, { 0.f, 20.f }, 0.5f ) )._hit.has_value() );

        const PhysicsCast    towards  = CastAlongX( { -5.f, 0.3f, -0.3f }, { 0.f, 20.f }, 0.5f );
        const PhysicsCastHit entering = RequireCastHit( jolt, towards );
        CHECK( entering._distance == Catch::Approx( 3.5f ).margin( 0.01f ) );
        CHECK( entering._normal.x == Catch::Approx( -1.f ).margin( 0.01f ) );
    }

    TEST_CASE( "A paused game tick simulates no time", "[physics]" )
    {
        CHECK( SimulatedTickSeconds( 0u, 1.f ) == 0.f );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, 0.f ) == 0.f );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, -1.f ) == 0.f );
    }

    TEST_CASE( "A game tick simulates its length scaled by simulation speed", "[physics]" )
    {
        const F32 tickSec = Time::MicrosecondsToSeconds<F32>( FIXED_UPDATE_RATE_US );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, 1.f ) == Catch::Approx( tickSec ) );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, 0.5f ) == Catch::Approx( tickSec * 0.5f ) );
    }

    TEST_CASE( "Collision sub-steps never exceed the sub-step length", "[physics]" )
    {
        constexpr F32 subStepSec = 1.f / to_F32( Config::Physics::DEFAULT_COLLISION_STEPS_PER_SECOND );

        for ( const F32 speed : { 0.25f, 1.f, 2.f, 10.f } )
        {
            const F32 stepSec = SimulatedTickSeconds( FIXED_UPDATE_RATE_US, speed );
            const I32 steps = CollisionStepsFor( stepSec );
            CHECK( stepSec / to_F32( steps ) <= subStepSec * 1.0001f );
            CHECK( ( steps == 1 || stepSec / to_F32( steps - 1 ) > subStepSec ) );
        }

        CHECK( CollisionStepsFor( 0.f ) == 1 );
    }

    TEST_CASE( "Collision sub-step rate follows the scene setting", "[physics][scene-settings]" )
    {
        const F32 stepSec = SimulatedTickSeconds( FIXED_UPDATE_RATE_US, 1.f );
        for ( const U32 rate : { Config::Physics::MIN_COLLISION_STEPS_PER_SECOND, 30u, 120u, Config::Physics::MAX_COLLISION_STEPS_PER_SECOND } )
        {
            const I32 steps = CollisionStepsFor( stepSec, rate );
            CHECK( stepSec / to_F32( steps ) <= 1.f / to_F32( rate ) * 1.0001f );
            CHECK( ( steps == 1 || stepSec / to_F32( steps - 1 ) > 1.f / to_F32( rate ) ) );
        }
        CHECK( CollisionStepsFor( stepSec, 240u ) > CollisionStepsFor( stepSec, 60u ) );
    }

    TEST_CASE( "Scene physics settings default when the XML has no physics values", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document tree;
        UnitTests::PutXML( tree.root(), "options.visibility", 100.f );
        CHECK( LoadPhysicsSceneSettings( tree.root() ) == PhysicsSceneSettings{} );

        UnitTests::PutXML( tree.root(), "physics.velocitySteps", 20 );
        const PhysicsSceneSettings partial = LoadPhysicsSceneSettings( tree.root() );
        CHECK( partial._velocitySteps == 20u );
        CHECK( partial._gravity == DEFAULT_GRAVITY );
        CHECK( partial._collisionStepsPerSecond == Config::Physics::DEFAULT_COLLISION_STEPS_PER_SECOND );
        CHECK( partial._positionSteps == Config::Physics::DEFAULT_POSITION_STEPS );
    }

    TEST_CASE( "Scene physics settings survive a save and load", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        PhysicsSceneSettings settings;
        settings._gravity = float3{ 1.f, -3.5f, 2.f };
        settings._collisionStepsPerSecond = 120u;
        settings._velocitySteps = 16u;
        settings._positionSteps = 4u;

        XML::Document tree;
        SavePhysicsSceneSettings( tree.root(), settings );
        CHECK( LoadPhysicsSceneSettings( tree.root() ) == settings );
    }

    TEST_CASE( "Scene physics settings are sanitized before saving", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        PhysicsSceneSettings invalid;
        invalid._gravity.x = std::numeric_limits<F32>::quiet_NaN();
        invalid._collisionStepsPerSecond = 0u;
        invalid._velocitySteps = Config::Physics::MAX_VELOCITY_STEPS + 1u;
        invalid._positionSteps = 0u;

        XML::Document tree;
        SavePhysicsSceneSettings( tree.root(), invalid );
        const PhysicsSceneSettings saved = LoadPhysicsSceneSettings( tree.root() );
        CHECK( saved._gravity == DEFAULT_GRAVITY );
        CHECK( saved._collisionStepsPerSecond == Config::Physics::MIN_COLLISION_STEPS_PER_SECOND );
        CHECK( saved._velocitySteps == Config::Physics::MAX_VELOCITY_STEPS );
        CHECK( saved._positionSteps == Config::Physics::MIN_POSITION_STEPS );
    }

    TEST_CASE( "Scene physics settings clamp counts and reject malformed values without wrapping", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        XML::Document tree;
        UnitTests::PutXML( tree.root(), "physics.collisionStepsPerSecond", -5 );
        UnitTests::PutXML( tree.root(), "physics.velocitySteps", "999999999999999999999" );
        UnitTests::PutXML( tree.root(), "physics.positionSteps", "abc" );
        PhysicsSceneSettings loaded = LoadPhysicsSceneSettings( tree.root() );
        CHECK( loaded._collisionStepsPerSecond == Config::Physics::MIN_COLLISION_STEPS_PER_SECOND );
        CHECK( loaded._velocitySteps == Config::Physics::MAX_VELOCITY_STEPS );
        CHECK( loaded._positionSteps == Config::Physics::DEFAULT_POSITION_STEPS );

        UnitTests::PutXML( tree.root(), "physics.collisionStepsPerSecond", 100000 );
        UnitTests::PutXML( tree.root(), "physics.velocitySteps", -1 );
        UnitTests::PutXML( tree.root(), "physics.positionSteps", 0 );
        loaded = LoadPhysicsSceneSettings( tree.root() );
        CHECK( loaded._collisionStepsPerSecond == Config::Physics::MAX_COLLISION_STEPS_PER_SECOND );
        CHECK( loaded._velocitySteps == Config::Physics::MIN_VELOCITY_STEPS );
        CHECK( loaded._positionSteps == Config::Physics::MIN_POSITION_STEPS );

        UnitTests::PutXML( tree.root(), "physics.collisionStepsPerSecond", "1.5" );
        CHECK( LoadPhysicsSceneSettings( tree.root() )._collisionStepsPerSecond == Config::Physics::DEFAULT_COLLISION_STEPS_PER_SECOND );
    }

    TEST_CASE( "Scene physics gravity resets to the default when malformed or non-finite", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        XML::Document tree;
        UnitTests::PutXML( tree.root(), "physics.gravity@y", -2.f );
        CHECK( LoadPhysicsSceneSettings( tree.root() )._gravity == float3{ DEFAULT_GRAVITY.x, -2.f, DEFAULT_GRAVITY.z } );

        UnitTests::PutXML( tree.root(), "physics.gravity@x", "nan" );
        CHECK( LoadPhysicsSceneSettings( tree.root() )._gravity == DEFAULT_GRAVITY );

        UnitTests::PutXML( tree.root(), "physics.gravity@x", "0" );
        UnitTests::PutXML( tree.root(), "physics.gravity@z", "inf" );
        CHECK( LoadPhysicsSceneSettings( tree.root() )._gravity == DEFAULT_GRAVITY );

        UnitTests::PutXML( tree.root(), "physics.gravity@z", "oops" );
        CHECK( LoadPhysicsSceneSettings( tree.root() )._gravity == DEFAULT_GRAVITY );
    }

    TEST_CASE( "Jolt applies each activated scene's settings and resets to defaults", "[physics][jolt][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        PhysicsJolt jolt{ context };
        REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
        SCOPE_EXIT { CHECK( jolt.closePhysicsAPI() ); };

        const U64 stepUS = 100000u;
        CHECK( PhysicsJoltRayTestAccess::worldSettings( jolt ) == PhysicsSceneSettings{} );
        const F32 defaultVelocity = PhysicsJoltRayTestAccess::stepFallingSphereVelocityY( jolt, stepUS );
        CHECK( defaultVelocity == Catch::Approx( DEFAULT_GRAVITY.y * 0.1f ).epsilon( 0.01 ) );

        PhysicsSceneSettings moon;
        moon._gravity = float3{ 0.f, -1.62f, 0.f };
        moon._collisionStepsPerSecond = 120u;
        moon._velocitySteps = 24u;
        moon._positionSteps = 5u;
        jolt.applySceneSettings( moon );
        CHECK( PhysicsJoltRayTestAccess::worldSettings( jolt ) == moon );
        CHECK( PhysicsJoltRayTestAccess::stepFallingSphereVelocityY( jolt, stepUS ) == Catch::Approx( -1.62f * 0.1f ).epsilon( 0.01 ) );

        // Re-activating a scene that has no physics values applies defaults again
        jolt.applySceneSettings( PhysicsSceneSettings{} );
        CHECK( PhysicsJoltRayTestAccess::worldSettings( jolt ) == PhysicsSceneSettings{} );
        CHECK( PhysicsJoltRayTestAccess::stepFallingSphereVelocityY( jolt, stepUS ) == Catch::Approx( defaultVelocity ) );

        PhysicsSceneSettings invalid;
        invalid._gravity = float3{ std::numeric_limits<F32>::quiet_NaN(), 0.f, 0.f };
        invalid._collisionStepsPerSecond = 0u;
        invalid._velocitySteps = 1000u;
        invalid._positionSteps = 0u;
        jolt.applySceneSettings( invalid );
        const PhysicsSceneSettings applied = PhysicsJoltRayTestAccess::worldSettings( jolt );
        CHECK( applied._gravity == DEFAULT_GRAVITY );
        CHECK( applied._collisionStepsPerSecond == Config::Physics::MIN_COLLISION_STEPS_PER_SECOND );
        CHECK( applied._velocitySteps == Config::Physics::MAX_VELOCITY_STEPS );
        CHECK( applied._positionSteps == Config::Physics::MIN_POSITION_STEPS );
    }

    TEST_CASE( "Physics phase timing reports the worst present, summed over its ticks", "[physics]" )
    {
        PhysicsPhaseTimer timer;

        timer.addTick( 800u );
        timer.addTick( 800u );
        timer.addTick( 800u );
        timer.addTick( 800u );
        timer.endPresent();

        timer.addTick( 500u );
        timer.endPresent();

        timer.endPresent();

        CHECK( timer._maxPresentUS == 3200u );
        CHECK( timer._totalUS == 3700u );
        CHECK( timer._currentPresentUS == 0u );

        timer.resetWindow();
        CHECK( timer._maxPresentUS == 0u );
        CHECK( timer._totalUS == 0u );
    }

    TEST_CASE( "Collider sizes use the magnitude of mirrored scales", "[physics]" )
    {
        const float3 unitHalfExtent{ 1.f, 1.f, 1.f };

        SECTION( "Sphere radius" )
        {
            CHECK( ScaledSphereRadius( unitHalfExtent, float3{ 2.f, 2.f, 2.f } ) == Catch::Approx( 2.f ) );
            CHECK( ScaledSphereRadius( unitHalfExtent, float3{ -2.f, -2.f, -2.f } ) == Catch::Approx( 2.f ) );
            CHECK( ScaledSphereRadius( unitHalfExtent, float3{ 1.f, -3.f, 1.f } ) == Catch::Approx( 3.f ) );
        }

        SECTION( "Box half extents" )
        {
            constexpr F32 minHalfExtent = 0.01f;
            const float3 mirrored = ScaledBoxHalfExtents( float3{ 1.f, 2.f, 0.f }, float3{ -2.f, 1.f, 5.f }, minHalfExtent );
            CHECK( mirrored.x == Catch::Approx( 2.f ) );
            CHECK( mirrored.y == Catch::Approx( 2.f ) );
            CHECK( mirrored.z == Catch::Approx( minHalfExtent ) );
        }
    }

    TEST_CASE( "Quad colliders stay on the rendered surface at any scale", "[physics]" )
    {
        constexpr F32 minHalfExtent = 0.01f;
        constexpr F32 margin = Quad3D::BOUNDS_DEPTH_MARGIN;
        const float3 groundScale{ 400.f, 400.f, 400.f };

        SECTION( "A flat quad's collider is the thin clamp around its plane" )
        {
            const BoundingBox renderBounds{ float3{ -0.5f, -0.5f, 0.f }, float3{ 0.5f, 0.5f, margin } };
            const BoundingBox collider = Quad3D::ColliderBounds( renderBounds );
            const float3 half = ScaledBoxHalfExtents( collider.getHalfExtent(), groundScale, minHalfExtent );
            const F32 top = collider.getCenter().z * groundScale.z + half.z;
            CHECK( top == Catch::Approx( minHalfExtent ) );
            CHECK( half.x == Catch::Approx( 200.f ) );
        }

        SECTION( "A quad with depth between its corners keeps that depth" )
        {
            const BoundingBox renderBounds{ float3{ -0.5f, -0.5f, -0.25f }, float3{ 0.5f, 0.5f, 0.25f + margin } };
            const BoundingBox collider = Quad3D::ColliderBounds( renderBounds );
            CHECK( collider._min.z == Catch::Approx( -0.25f ) );
            CHECK( collider._max.z == Catch::Approx( 0.25f ) );
        }

        SECTION( "A small local offset counts once the node's scale makes it visible" )
        {
            // A flat quad at local z = 0.0005 under a 400x scale renders at z = 0.2
            const BoundingBox renderBounds{ float3{ -0.5f, -0.5f, 0.0005f }, float3{ 0.5f, 0.5f, 0.0005f + margin } };
            const BoundingBox collider = Quad3D::ColliderBounds( renderBounds );
            float3 offset;
            REQUIRE( ScaledShapeOffset( collider.getCenter(), groundScale, 0.001f, offset ) );
            CHECK( offset.z == Catch::Approx( 0.2f ).margin( 1e-4f ) );
            CHECK_FALSE( ScaledShapeOffset( collider.getCenter(), float3{ 1.f, 1.f, 1.f }, 0.001f, offset ) );
        }

        SECTION( "Mirrored scale mirrors the offset" )
        {
            float3 offset;
            REQUIRE( ScaledShapeOffset( float3{ 0.f, 0.f, 0.5f }, float3{ 1.f, 1.f, -2.f }, 0.001f, offset ) );
            CHECK( offset.z == Catch::Approx( -1.f ) );
        }
    }

    TEST_CASE( "Pose position tolerance grows with distance from the origin", "[physics]" )
    {
        const F32 nearTolerance = PositionTolerance( float3{ 0.f, 0.f, 0.f } );
        CHECK( nearTolerance > 0.f );
        CHECK( PositionTolerance( float3{ 10.f, 5.f, -3.f } ) == nearTolerance );

        const float3 middlePosition{ 3000.f, 0.f, 0.f };
        const float3 farPosition{ 0.f, 0.f, -10000.f };
        CHECK( PositionTolerance( middlePosition ) > nearTolerance );
        CHECK( PositionTolerance( farPosition ) > PositionTolerance( middlePosition ) );

        // Far from the origin the tolerance spans several float steps, so precision noise is not a pose change,
        // while a 10 cm move still is.
        constexpr F32 rotationTolerance = 1e-5f;
        const quatf rotation( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 35.f } ) );
        const F32 farStep = std::nextafter( 10000.f, F32_MAX ) - 10000.f;
        CHECK( IsSamePose( farPosition, rotation, farPosition + float3{ 0.f, 0.f, 4.f * farStep }, rotation, PositionTolerance( farPosition ), rotationTolerance ) );
        CHECK_FALSE( IsSamePose( farPosition, rotation, farPosition + float3{ 0.f, 0.1f, 0.f }, rotation, PositionTolerance( farPosition ), rotationTolerance ) );
    }

    TEST_CASE( "Body and node poses are compared within tolerance", "[physics]" )
    {
        constexpr F32 positionTolerance = 1e-3f;
        constexpr F32 rotationTolerance = 1e-5f;

        const float3 position{ 785.f, 24.f, 190.f };
        const quatf rotation( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 35.f } ) );
        const quatf negated( -rotation.X(), -rotation.Y(), -rotation.Z(), -rotation.W() );

        CHECK( IsSamePose( position, rotation, position, rotation, positionTolerance, rotationTolerance ) );
        CHECK( IsSamePose( position, rotation, position + float3{ 0.0005f, 0.f, 0.f }, rotation, positionTolerance, rotationTolerance ) );
        CHECK( IsSamePose( position, rotation, position, negated, positionTolerance, rotationTolerance ) );

        CHECK_FALSE( IsSamePose( position, rotation, position + float3{ 0.f, 0.01f, 0.f }, rotation, positionTolerance, rotationTolerance ) );

        const quatf rotated( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 36.f } ) );
        CHECK_FALSE( IsSamePose( position, rotation, position, rotated, positionTolerance, rotationTolerance ) );
    }

    TEST_CASE( "Physics capacities round-trip through the global configuration XML", "[physics][configuration][xml]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                                ( "divide-physics-config-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        constexpr const char* fileName = "config.xml";
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        const ResourcePath path{ directory.string() };

        SECTION( "values load from XML and survive a save" )
        {
            {
                std::ofstream output{ directory / fileName };
                output << "<config><physics><maxBodies>4096</maxBodies><maxBodyPairs>8192</maxBodyPairs>"
                          "<maxContactConstraints>2048</maxContactConstraints></physics></config>";
                REQUIRE( output.good() );
            }
            Configuration loaded{};
            REQUIRE( XML::loadFromXML( loaded, path, fileName ) );
            CHECK( loaded.physics.maxBodies == 4096u );
            CHECK( loaded.physics.maxBodyPairs == 8192u );
            CHECK( loaded.physics.maxContactConstraints == 2048u );

            REQUIRE( XML::saveToXML( loaded, path, fileName ) );
            Configuration reloaded{};
            REQUIRE( XML::loadFromXML( reloaded, path, fileName ) );
            CHECK( reloaded.physics.maxBodies == 4096u );
            CHECK( reloaded.physics.maxBodyPairs == 8192u );
            CHECK( reloaded.physics.maxContactConstraints == 2048u );
        }

        SECTION( "missing values keep the defaults" )
        {
            {
                std::ofstream output{ directory / fileName };
                output << "<config><runtime><assetLoaderThreads>2</assetLoaderThreads></runtime></config>";
                REQUIRE( output.good() );
            }
            Configuration loaded{};
            REQUIRE( XML::loadFromXML( loaded, path, fileName ) );
            CHECK( loaded.physics.maxBodies == Config::Physics::DEFAULT_CAPACITY );
            CHECK( loaded.physics.maxBodyPairs == Config::Physics::DEFAULT_CAPACITY );
            CHECK( loaded.physics.maxContactConstraints == Config::Physics::DEFAULT_CAPACITY );
        }

        SECTION( "malformed values keep defaults while valid values are read unchanged" )
        {
            {
                std::ofstream output{ directory / fileName };
                output << "<config><physics><maxBodies>not-a-number</maxBodies>"
                          "<maxBodyPairs>0</maxBodyPairs><maxContactConstraints>1048577</maxContactConstraints>"
                          "</physics></config>";
                REQUIRE( output.good() );
            }
            Configuration loaded{};
            REQUIRE( XML::loadFromXML( loaded, path, fileName ) );
            CHECK( loaded.physics.maxBodies == Config::Physics::DEFAULT_CAPACITY );
            CHECK( loaded.physics.maxBodyPairs == 0u );
            CHECK( loaded.physics.maxContactConstraints == Config::Physics::MAX_CAPACITY + 1u );
        }

        SECTION( "capacity values are preserved by configuration serialization" )
        {
            {
                std::ofstream output{ directory / fileName };
                output << "<config><physics/></config>";
                REQUIRE( output.good() );
            }
            Configuration invalid{};
            REQUIRE( XML::loadFromXML( invalid, path, fileName ) );
            invalid.physics.maxBodies = 0u;
            invalid.physics.maxBodyPairs = Config::Physics::MAX_CAPACITY + 1u;
            REQUIRE( XML::saveToXML( invalid, path, fileName ) );

            XML::Document tree;
            REQUIRE( XML::readXML( path / fileName, tree ) );
            CHECK( UnitTests::GetXML<U32>( tree.root(), "config.physics.maxBodies" ) == 0u );
            CHECK( UnitTests::GetXML<U32>( tree.root(), "config.physics.maxBodyPairs" ) == Config::Physics::MAX_CAPACITY + 1u );
        }
    }

    TEST_CASE( "Jolt applies the configured global capacities", "[physics][jolt]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };

        SECTION( "default values reach the world" )
        {
            PhysicsJolt jolt{ context };
            const ErrorCode initResult = jolt.initPhysicsAPI( 1.f );
            SCOPE_EXIT
            {
                if ( initResult == ErrorCode::NO_ERR )
                {
                    CHECK( jolt.closePhysicsAPI() );
                }
            };
            REQUIRE( initResult == ErrorCode::NO_ERR );
            const PhysicsBodyCounts counts = jolt.bodyCounts();
            CHECK( counts._bodyCap == context.config().physics.maxBodies );
            CHECK( counts._pairCap == context.config().physics.maxBodyPairs );
            CHECK( counts._contactCap == context.config().physics.maxContactConstraints );
            CHECK( counts._bodies == 0u );
        }

        SECTION( "configured values reach the world" )
        {
            context.config().physics.maxBodies = 2048u;
            context.config().physics.maxBodyPairs = 8192u;
            context.config().physics.maxContactConstraints = 512u;

            PhysicsJolt jolt{ context };
            const ErrorCode initResult = jolt.initPhysicsAPI( 1.f );
            SCOPE_EXIT
            {
                if ( initResult == ErrorCode::NO_ERR )
                {
                    CHECK( jolt.closePhysicsAPI() );
                }
            };
            REQUIRE( initResult == ErrorCode::NO_ERR );
            const PhysicsBodyCounts counts = jolt.bodyCounts();
            CHECK( counts._bodyCap == 2048u );
            CHECK( counts._pairCap == 8192u );
            CHECK( counts._contactCap == 512u );
        }

        SECTION( "invalid values are clamped in the configuration on initialization" )
        {
            context.config().physics.maxBodies = 0u;
            context.config().physics.maxBodyPairs = Config::Physics::MAX_CAPACITY + 1u;
            context.config().physics.maxContactConstraints = 300u;

            PhysicsJolt jolt{ context };
            const ErrorCode initResult = jolt.initPhysicsAPI( 1.f );
            SCOPE_EXIT
            {
                if ( initResult == ErrorCode::NO_ERR )
                {
                    CHECK( jolt.closePhysicsAPI() );
                }
            };
            REQUIRE( initResult == ErrorCode::NO_ERR );
            const PhysicsBodyCounts counts = jolt.bodyCounts();
            CHECK( counts._bodyCap == 1u );
            CHECK( counts._pairCap == Config::Physics::MAX_CAPACITY );
            CHECK( counts._contactCap == 300u );
            CHECK( context.config().physics.maxBodies == 1u );
            CHECK( context.config().physics.maxBodyPairs == Config::Physics::MAX_CAPACITY );
        }

        SECTION( "a raised contact limit can be stepped" )
        {
            // Every step reserves scratch memory for the whole contact limit, however few contacts there are
            context.config().physics.maxContactConstraints = 32768u;

            PhysicsJolt jolt{ context };
            const ErrorCode initResult = jolt.initPhysicsAPI( 1.f );
            SCOPE_EXIT
            {
                if ( initResult == ErrorCode::NO_ERR )
                {
                    CHECK( jolt.closePhysicsAPI() );
                }
            };
            REQUIRE( initResult == ErrorCode::NO_ERR );
            CHECK( jolt.bodyCounts()._contactCap == 32768u );
            // The contacts alone take 15 MiB. Check the size here because the heap fallback would hide a smaller block.
            CHECK( jolt.bodyCounts()._tempAllocatorMiB > 15u );

            PhysicsJoltRayTestAccess::FluidProbeSetup setup{};
            setup._ticks = 2u;
            CHECK( PhysicsJoltRayTestAccess::probeFluidVolume( jolt, setup )._valid );
        }
    }
    namespace
    {
        class ScopedCacheDirectory
        {
        public:
            ScopedCacheDirectory()
            {
                static std::atomic_uint32_t counter = 0u;
                _path = getTemporaryDirectory().fileSystemPath() /
                        ("divide_jolt_shape_cache_" + std::to_string(counter.fetch_add(1u)) + "_" +
                         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
                REQUIRE(removeDirectory(ResourcePath{ _path }) == FileError::NONE);
            }

            ~ScopedCacheDirectory()
            {
                const FileError removeError = removeDirectory( ResourcePath{ _path } );
                DIVIDE_UNUSED( removeError );
            }

            [[nodiscard]] const std::filesystem::path& path() const { return _path; }

            [[nodiscard]] std::vector<std::filesystem::path> cacheFiles() const
            {
                std::vector<std::filesystem::path> files;
                vector<DirectoryEntry> entries;
                if (listDirectory(ResourcePath{ _path }, false, entries) == FileError::NONE)
                {
                    for (const DirectoryEntry& entry : entries)
                    {
                        files.push_back(_path / entry._path.fileSystemPath());
                    }
                }
                std::sort(files.begin(), files.end());
                return files;
            }

        private:
            std::filesystem::path _path;
        };

        std::vector<char> ReadAll(const std::filesystem::path& path)
        {
            std::ifstream file(path, std::ios::binary);
            return std::vector<char>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        }

        void WriteAll(const std::filesystem::path& path, const std::vector<char>& bytes)
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }

        /// One cache-owner lifetime: a fresh Jolt backend, hence a fresh in-memory cache
        template<typename Fn>
        void WithJolt(const std::filesystem::path& directory, const bool cacheEnabled, Fn&& fn)
        {
            Application app;
            PlatformContext context{ app };
            PhysicsJolt jolt{ context };
            REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
            SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };
            PhysicsJoltRayTestAccess::configureShapeCache(jolt, ResourcePath{ directory }, cacheEnabled);
            fn(jolt);
        }
    }

    TEST_CASE( "Terrain heightfields preserve local triangles and miss rectangular padding", "[physics][jolt][terrain][cache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), true, [&](PhysicsJolt& jolt)
        {
            auto terrain = PhysicsJoltRayTestAccess::probeTerrain(jolt, { 6u, 9u }, 0.f);
            REQUIRE(terrain._valid);
            CHECK_FALSE(terrain._outsideHit);
            CHECK(terrain._hitHeights.x == Catch::Approx(6.105f).margin(0.02f));
            CHECK(terrain._hitHeights.y == Catch::Approx(6.275f).margin(0.02f));
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._cooks == 1u);
            CHECK(PhysicsJoltRayTestAccess::probeTerrain(jolt, { 6u, 9u }, 0.f)._valid);
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._memoryHits == 1u);
            CHECK_FALSE(PhysicsJoltRayTestAccess::probeTerrain(jolt, { 6u, 9u }, 0.f, true)._valid);
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._cooks == 1u);
            CHECK_FALSE(PhysicsJoltRayTestAccess::probeTerrain(jolt, { 1u, 1u }, 0.f, true)._valid);
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._cooks == 1u);

            terrain = PhysicsJoltRayTestAccess::probeTerrain(jolt, { 6u, 9u }, 1.f);
            CHECK(terrain._valid);
            CHECK(terrain._hitHeights.x == Catch::Approx(8.105f).margin(0.02f));
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._cooks == 2u);
        });
        WithJolt(directory.path(), true, [&](PhysicsJolt& jolt)
        {
            const auto restored = PhysicsJoltRayTestAccess::probeTerrain(jolt, { 6u, 9u }, 0.f);
            CHECK(restored._valid);
            CHECK_FALSE(restored._outsideHit);
            CHECK(restored._hitHeights.x == Catch::Approx(6.105f).margin(0.02f));
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._diskHits == 1u);
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._cooks == 0u);
        });
        for (const auto& file : directory.cacheFiles())
        {
            auto bytes = ReadAll(file);
            REQUIRE(bytes.size() > PhysicsJoltRayTestAccess::SHAPE_CACHE_HEADER_SIZE);
            bytes.back() ^= 1;
            WriteAll(file, bytes);
        }
        WithJolt(directory.path(), true, [&](PhysicsJolt& jolt)
        {
            CHECK(PhysicsJoltRayTestAccess::probeTerrain(jolt, { 6u, 9u }, 0.f)._valid);
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._diskRejects == 1u);
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._cooks == 1u);
        });
    }

    TEST_CASE( "A main-size Jolt heightfield fits the retained shape budget", "[.terrain-budget]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), true, [&](PhysicsJolt& jolt)
        {
            const auto field = PhysicsJoltRayTestAccess::probeTerrain(jolt, { 2048u, 2048u }, 0.f);
            REQUIRE(field._valid);
            CAPTURE(field._cookedBytes);
            CHECK(field._cookedBytes <= 16u * 1024u * 1024u);
        });
        WithJolt(directory.path(), true, [&](PhysicsJolt& jolt)
        {
            const auto field = PhysicsJoltRayTestAccess::probeTerrain(jolt, { 2048u, 2048u }, 0.f);
            REQUIRE(field._valid);
            CHECK(PhysicsJoltRayTestAccess::shapeCacheCounters(jolt)._diskHits == 1u);
        });
    }

    TEST_CASE( "Cooked Jolt shapes are shared in memory and survive scale changes", "[physics][jolt][mesh][cache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        ScopedCacheDirectory directory;

        for ( const bool convexHull : { false, true } )
        {
            WithJolt( directory.path(), true, [&]( PhysicsJolt& jolt )
            {
                const auto first = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, convexHull, 1.f, float3{ 1.f, 1.f, 1.f } );
                const auto scaled = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, convexHull, 1.f, float3{ 2.f, 1.f, 3.f } );
                const auto mirrored = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, convexHull, 1.f, float3{ -2.f, 1.f, 1.f } );
                REQUIRE( first._valid );
                REQUIRE( scaled._valid );
                REQUIRE( mirrored._valid );
                CHECK( first._shape == scaled._shape );
                CHECK( first._shape == mirrored._shape );
                CHECK( scaled._scaledExtents.x == Catch::Approx( first._scaledExtents.x * 2.f ).margin( 0.01 ) );
                CHECK( scaled._scaledExtents.z == Catch::Approx( first._scaledExtents.z * 3.f ).margin( 0.01 ) );
                CHECK( mirrored._scaledExtents.x == Catch::Approx( first._scaledExtents.x * 2.f ).margin( 0.01 ) );

                const auto counters = PhysicsJoltRayTestAccess::shapeCacheCounters( jolt );
                CHECK( counters._cooks == 1u );
                CHECK( counters._memoryHits == 2u );
                CHECK( counters._memoryEntries == 1u );
            } );
            REQUIRE( removeDirectory( ResourcePath{ directory.path() } ) == FileError::NONE );
        }
    }

    TEST_CASE( "Jolt shape cache keys separate geometry and collider mode", "[physics][jolt][mesh][cache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        ScopedCacheDirectory directory;

        WithJolt( directory.path(), true, [&]( PhysicsJolt& jolt )
        {
            const float3 unitScale{ 1.f, 1.f, 1.f };
            const auto mesh = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, false, 1.f, unitScale );
            const auto hull = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, true, 1.f, unitScale );
            const auto larger = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, false, 2.f, unitScale );
            REQUIRE( mesh._valid );
            REQUIRE( hull._valid );
            REQUIRE( larger._valid );
            CHECK( mesh._shape != hull._shape );
            CHECK( mesh._shape != larger._shape );
            CHECK( larger._scaledExtents.x == Catch::Approx( mesh._scaledExtents.x * 2.f ).margin( 0.01 ) );

            const auto counters = PhysicsJoltRayTestAccess::shapeCacheCounters( jolt );
            CHECK( counters._cooks == 3u );
            CHECK( counters._memoryHits == 0u );
            CHECK( counters._memoryEntries == 3u );
        } );
        CHECK( directory.cacheFiles().size() == 3u );
    }

    TEST_CASE( "Jolt cooked shapes restore from disk in a later cache lifetime", "[physics][jolt][mesh][cache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        ScopedCacheDirectory directory;

        PhysicsJoltRayTestAccess::ShapeCacheProbe cooked[2];
        WithJolt( directory.path(), true, [&]( PhysicsJolt& jolt )
        {
            cooked[0] = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, false, 1.5f, float3{ 1.f, 2.f, 1.f } );
            cooked[1] = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, true, 1.5f, float3{ 1.f, 2.f, 1.f } );
            const auto counters = PhysicsJoltRayTestAccess::shapeCacheCounters( jolt );
            CHECK( counters._cooks == 2u );
            CHECK( counters._diskWrites == 2u );
        } );
        REQUIRE( directory.cacheFiles().size() == 2u );

        WithJolt( directory.path(), true, [&]( PhysicsJolt& jolt )
        {
            for ( U32 i = 0u; i < 2u; ++i )
            {
                const auto restored = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, i == 1u, 1.5f, float3{ 1.f, 2.f, 1.f } );
                REQUIRE( restored._valid );
                CHECK( restored._scaledExtents.x == Catch::Approx( cooked[i]._scaledExtents.x ) );
                CHECK( restored._scaledExtents.y == Catch::Approx( cooked[i]._scaledExtents.y ) );
                CHECK( restored._scaledExtents.z == Catch::Approx( cooked[i]._scaledExtents.z ) );
            }
            const auto counters = PhysicsJoltRayTestAccess::shapeCacheCounters( jolt );
            CHECK( counters._cooks == 0u );
            CHECK( counters._diskHits == 2u );
            CHECK( counters._diskRejects == 0u );

            PhysicsJoltRayTestAccess::releaseUnusedCachedShapes( jolt );
            CHECK( PhysicsJoltRayTestAccess::shapeCacheCounters( jolt )._memoryEntries == 0u );
            CHECK( PhysicsJoltRayTestAccess::acquireCachedCube( jolt, false, 1.5f, float3{ 1.f, 1.f, 1.f } )._valid );
            CHECK( PhysicsJoltRayTestAccess::shapeCacheCounters( jolt )._diskHits == 3u );
        } );
    }

    TEST_CASE( "Invalid Jolt shape cache files fall back to recooking and are repaired", "[physics][jolt][mesh][cache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        enum class Damage { FLIP_PAYLOAD, FLIP_CHECKSUM, BAD_VERSION, TRUNCATE_PAYLOAD, TRUNCATE_HEADER, EMPTY, EXTRA_BYTES, GARBAGE };
        for ( const bool convexHull : { false, true } )
        {
            for ( const Damage damage : { Damage::FLIP_PAYLOAD, Damage::FLIP_CHECKSUM, Damage::BAD_VERSION, Damage::TRUNCATE_PAYLOAD,
                                          Damage::TRUNCATE_HEADER, Damage::EMPTY, Damage::EXTRA_BYTES, Damage::GARBAGE } )
            {
                ScopedCacheDirectory directory;
                float3 reference{};
                WithJolt( directory.path(), true, [&]( PhysicsJolt& jolt )
                {
                    const auto probe = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, convexHull, 1.f, float3{ 1.f, 1.f, 1.f } );
                    REQUIRE( probe._valid );
                    reference = probe._scaledExtents;
                } );

                const auto files = directory.cacheFiles();
                REQUIRE( files.size() == 1u );
                std::vector<char> bytes = ReadAll( files[0] );
                REQUIRE( bytes.size() > PhysicsJoltRayTestAccess::SHAPE_CACHE_HEADER_SIZE );
                switch ( damage )
                {
                    case Damage::FLIP_PAYLOAD: bytes[bytes.size() / 2u + 8u] ^= 0x5A; break;
                    case Damage::FLIP_CHECKSUM: bytes[PhysicsJoltRayTestAccess::SHAPE_CACHE_CHECKSUM_OFFSET] ^= 0x01; break;
                    case Damage::BAD_VERSION: bytes[PhysicsJoltRayTestAccess::SHAPE_CACHE_VERSION_OFFSET] = static_cast<char>( bytes[PhysicsJoltRayTestAccess::SHAPE_CACHE_VERSION_OFFSET] + 1 ); break;
                    case Damage::TRUNCATE_PAYLOAD: bytes.resize( bytes.size() - 5u ); break;
                    case Damage::TRUNCATE_HEADER: bytes.resize( PhysicsJoltRayTestAccess::SHAPE_CACHE_HEADER_SIZE - 3u ); break;
                    case Damage::EMPTY: bytes.clear(); break;
                    case Damage::EXTRA_BYTES: bytes.push_back( 0 ); break;
                    case Damage::GARBAGE: std::fill( bytes.begin(), bytes.end(), static_cast<char>( 0xA5 ) ); break;
                    default: FAIL( "Unhandled damage kind" );
                }
                WriteAll( files[0], bytes );

                WithJolt( directory.path(), true, [&]( PhysicsJolt& jolt )
                {
                    const auto probe = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, convexHull, 1.f, float3{ 1.f, 1.f, 1.f } );
                    REQUIRE( probe._valid );
                    CHECK( probe._scaledExtents.x == Catch::Approx( reference.x ) );
                    const auto counters = PhysicsJoltRayTestAccess::shapeCacheCounters( jolt );
                    CHECK( counters._cooks == 1u );
                    CHECK( counters._diskHits == 0u );
                    CHECK( counters._diskRejects == 1u );
                    CHECK( counters._diskWrites == 1u );
                } );

                WithJolt( directory.path(), true, [&]( PhysicsJolt& jolt )
                {
                    REQUIRE( PhysicsJoltRayTestAccess::acquireCachedCube( jolt, convexHull, 1.f, float3{ 1.f, 1.f, 1.f } )._valid );
                    const auto counters = PhysicsJoltRayTestAccess::shapeCacheCounters( jolt );
                    CHECK( counters._diskHits == 1u );
                    CHECK( counters._cooks == 0u );
                } );
            }
        }
    }

    TEST_CASE( "A disabled Jolt shape cache neither shares nor persists shapes", "[physics][jolt][mesh][cache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        ScopedCacheDirectory directory;

        WithJolt( directory.path(), false, [&]( PhysicsJolt& jolt )
        {
            const auto first = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, false, 1.f, float3{ 1.f, 1.f, 1.f } );
            const auto scaled = PhysicsJoltRayTestAccess::acquireCachedCube( jolt, false, 1.f, float3{ 3.f, 1.f, 1.f } );
            REQUIRE( first._valid );
            REQUIRE( scaled._valid );
            CHECK( scaled._scaledExtents.x == Catch::Approx( first._scaledExtents.x * 3.f ).margin( 0.01 ) );

            const auto counters = PhysicsJoltRayTestAccess::shapeCacheCounters( jolt );
            CHECK( counters._cooks == 2u );
            CHECK( counters._memoryHits == 0u );
            CHECK( counters._memoryEntries == 0u );
            CHECK( counters._diskWrites == 0u );
        } );
        CHECK( directory.cacheFiles().empty() );
    }

    TEST_CASE( "Terrain creation rejects bad scale before cooking and retries only on a new pose or height revision", "[physics][jolt][terrain]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;

        WithJolt( directory.path(), false, [&]( PhysicsJolt& jolt )
        {
            constexpr U8 ready = 0u;
            constexpr U8 skipped = 1u;
            constexpr U8 poseRejected = 2u;
            constexpr U8 poseStillRejected = 3u;
            const auto steps = PhysicsJoltRayTestAccess::probeTerrainCreateGate( jolt );

            // Zero scale is rejected without scanning the heightfield, and the same pose is not retried.
            CHECK( steps[0]._result == poseRejected );
            CHECK( steps[0]._acquireCount == 0u );
            CHECK( steps[1]._result == skipped );
            CHECK( steps[1]._acquireCount == 0u );
            // A new valid pose retries and cooks.
            CHECK( steps[2]._result == ready );
            CHECK( steps[2]._acquireCount == 1u );
            // Finite scale whose cooked world bounds overflow still needs the cooked shape, then stops retrying.
            CHECK( steps[3]._result == poseRejected );
            CHECK( steps[3]._acquireCount == 2u );
            CHECK( steps[4]._result == skipped );
            CHECK( steps[4]._acquireCount == 2u );
            // A new height revision at the same pose is retried, without repeating the warning.
            CHECK( steps[5]._result == poseStillRejected );
            CHECK( steps[5]._acquireCount == 3u );
        } );
    }

    TEST_CASE( "Terrain scale rejects overflowed local bounds and keeps suspended colliders out until frame start", "[physics][jolt][terrain]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        const BoundingBox localBounds{ float3{ -32.f, 0.f, -32.f }, float3{ 32.f, 1.f, 32.f } };
        const float3 unitScale{ 1.f, 1.f, 1.f };
        const float3 overflowScale{ F32_MAX / 64.f, 1.f, 1.f };
        const float3 overflowTranslation{ 0.75f * F32_MAX, 0.f, 0.f };

        CHECK( PhysicsJoltRayTestAccess::acceptsTerrainPose( float3{}, unitScale, localBounds ) );
        CHECK_FALSE( PhysicsJoltRayTestAccess::acceptsTerrainPose( float3{}, float3{ F32_MAX, 1.f, 1.f }, localBounds ) );
        CHECK( PhysicsJoltRayTestAccess::acceptsTerrainPose( float3{}, overflowScale, localBounds ) );
        CHECK_FALSE( PhysicsJoltRayTestAccess::acceptsTerrainPose( overflowTranslation, overflowScale, localBounds ) );
        // One-frame move from a far unit-scale pose to origin with overflowScale: both endpoints are valid,
        // but shape-then-pose would publish the new scale at the old translation.
        CHECK( PhysicsJoltRayTestAccess::acceptsTerrainPose( overflowTranslation, unitScale, localBounds ) );
        CHECK( PhysicsJoltRayTestAccess::terrainSyncOrder( overflowTranslation, unitScale, float3{}, overflowScale, localBounds ) == 1u );
        // Tick move the other way: pending unit scale at the far translation is valid, but the body still
        // carries overflowScale until the next frame start, so the tick must reject that intermediate.
        CHECK( PhysicsJoltRayTestAccess::acceptsTerrainPose( float3{}, overflowScale, localBounds ) );
        CHECK_FALSE( PhysicsJoltRayTestAccess::acceptsTerrainPose( overflowTranslation, overflowScale, localBounds ) );
        CHECK( PhysicsJoltRayTestAccess::terrainMayRejoinBeforeFrameStart( false, true ) );
        CHECK_FALSE( PhysicsJoltRayTestAccess::terrainMayRejoinBeforeFrameStart( true, true ) );
        CHECK_FALSE( PhysicsJoltRayTestAccess::terrainMayRejoinBeforeFrameStart( false, false ) );

        WithJolt( directory.path(), false, [&]( PhysicsJolt& jolt )
        {
            CHECK( PhysicsJoltRayTestAccess::scalesTerrainHeightfield( jolt, { 64u, 64u }, unitScale ) );
            CHECK_FALSE( PhysicsJoltRayTestAccess::scalesTerrainHeightfield( jolt, { 64u, 64u }, float3{ F32_MAX, 1.f, 1.f } ) );
            // syncPoseFromSceneNode must validate against the applied scale, not the pending unit scale.
            CHECK( PhysicsJoltRayTestAccess::tickPoseSuspendsTerrainOverflow( jolt, overflowScale, overflowTranslation, unitScale, localBounds ) );
            CHECK( PhysicsJoltRayTestAccess::tickPoseKeepsTerrainInWorld( jolt, unitScale, float3{ 8.f, 0.f, 0.f }, unitScale, localBounds ) );
            CHECK( PhysicsJoltRayTestAccess::suspendsTerrainWhenHeightDataCleared( jolt ) );
            CHECK( PhysicsJoltRayTestAccess::rebuildsTerrainShapeWhenHeightDataReloaded( jolt ) );
            // Recook must re-validate the target pose; ShapeThenPose would otherwise publish the padded field far away.
            CHECK( PhysicsJoltRayTestAccess::suspendsTerrainWhenReloadExpandsBoundsDuringPoseChange( jolt ) );
            // Height revision must run before pose rejection so a shrinking reload is not stuck on the old padded field.
            CHECK( PhysicsJoltRayTestAccess::keepsTerrainWhenReloadShrinksBoundsDuringPoseChange( jolt ) );

            // Scene box can accept a pose whose cooked padded heightfield world bounds overflow.
            const float3 paddedScale{ F32_MAX / 80.f, 1.f, 1.f };
            const float3 paddedTranslation{ 0.55f * F32_MAX, 0.f, 0.f };
            const BoundingBox narrowBounds{ float3{ -16.f, 0.f, -32.f }, float3{ 16.f, 1.f, 32.f } };
            CHECK( PhysicsJoltRayTestAccess::acceptsTerrainPose( paddedTranslation, paddedScale, narrowBounds ) );
            CHECK_FALSE( PhysicsJoltRayTestAccess::acceptsCookedTerrainPose( jolt, { 32u, 64u }, paddedTranslation, paddedScale ) );
            CHECK( PhysicsJoltRayTestAccess::acceptsCookedTerrainPose( jolt, { 32u, 64u }, float3{}, unitScale ) );
            CHECK_FALSE( PhysicsJoltRayTestAccess::acceptsCookedTerrainPose( jolt, { 9u, 64u }, paddedTranslation, paddedScale ) );
        } );
    }

    TEST_CASE( "Fluid settings clamp into range and replace non-finite values", "[physics][water]" )
    {
        PhysicsFluidSettings settings{};
        CHECK_FALSE(SanitizePhysicsFluidSettings(settings));
        CHECK(settings == PhysicsFluidSettings{});

        settings._buoyancy = std::numeric_limits<F32>::quiet_NaN();
        settings._linearDrag = 20.f;
        settings._angularDrag = -1.f;
        settings._flowVelocity = { std::numeric_limits<F32>::infinity(), 2.f, -3.f };
        CHECK(SanitizePhysicsFluidSettings(settings));
        CHECK(settings._buoyancy == Config::Physics::DEFAULT_FLUID_BUOYANCY);
        CHECK(settings._linearDrag == Config::Physics::MAX_FLUID_DRAG);
        CHECK(settings._angularDrag == 0.f);
        CHECK(settings._flowVelocity == float3{ 0.f, 2.f, -3.f });

        settings._buoyancy = 5.f;
        CHECK(SanitizePhysicsFluidSettings(settings));
        CHECK(settings._buoyancy == Config::Physics::MAX_FLUID_BUOYANCY);
        CHECK_FALSE(SanitizePhysicsFluidSettings(settings));
    }

    TEST_CASE( "Water volume slots are reused and only usable boxes count as active", "[physics][jolt][water]" )
    {
        JoltFluidVolumes volumes;
        const U32 first = volumes.acquire();
        const U32 second = volumes.acquire();
        CHECK(first != second);
        CHECK(volumes.activeCount() == 0u);

        CHECK(volumes.update(first, BoundingBox(float3{ -1.f, -1.f, -1.f }, float3{ 1.f, 0.f, 1.f }), {}));
        CHECK(volumes.activeCount() == 1u);
        CHECK_FALSE(volumes.update(second, BoundingBox(float3{ -1.f, 0.f, -1.f }, float3{ 1.f, 0.f, 1.f }), {}));
        CHECK_FALSE(volumes.update(second, BoundingBox(float3{ -1.f, -1.f, -1.f }, float3{ std::numeric_limits<F32>::infinity(), 0.f, 1.f }), {}));
        CHECK(volumes.activeCount() == 1u);

        volumes.setActive(first, false);
        CHECK(volumes.activeCount() == 0u);
        volumes.setActive(first, true);
        CHECK(volumes.activeCount() == 1u);

        volumes.release(first);
        volumes.release(first);
        CHECK(volumes.activeCount() == 0u);
        CHECK_FALSE(volumes.update(first, BoundingBox(float3{ -1.f, -1.f, -1.f }, float3{ 1.f, 0.f, 1.f }), {}));
        CHECK(volumes.acquire() == first);
    }

    TEST_CASE( "Water volumes float, sink, drag and push bodies inside them only", "[physics][jolt][water]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            using Setup = PhysicsJoltRayTestAccess::FluidProbeSetup;

            SECTION("A body lighter than the fluid rises and settles at its floating depth")
            {
                Setup setup{};
                setup._fluid._linearDrag = Config::Physics::MAX_FLUID_DRAG;
                setup._ticks = 1200u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._activeVolumes == 1u);
                CHECK(result._buoyantImpulses > 0u);
                // A 1 m box at buoyancy 1.1 keeps 1 / 1.1 of its height under the surface at y = 0
                CHECK(result._finalPosition.y == Catch::Approx(0.5f - 1.f / 1.1f).margin(0.05f));
                CHECK(std::abs(result._finalVelocity.y) < 0.05f);
                CHECK(result._asleep);
            }
            SECTION("A body asleep in the fluid wakes and rises when the surface moves")
            {
                Setup setup{};
                setup._fluid._linearDrag = Config::Physics::MAX_FLUID_DRAG;
                setup._ticks = 1200u;
                setup._raiseSurfaceBy = 1.f;
                setup._ticksAfterRaise = 1200u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                REQUIRE(result._asleepBeforeRaise);
                CHECK(result._finalPosition.y == Catch::Approx(1.5f - 1.f / 1.1f).margin(0.05f));
            }
            SECTION("A body heavier than the fluid sinks, slower than in free fall")
            {
                Setup setup{};
                setup._fluid._buoyancy = 0.5f;
                setup._ticks = 60u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._finalPosition.y < setup._bodyStart.y - 0.5f);
                CHECK(result._finalVelocity.y < 0.f);
                CHECK(result._finalVelocity.y > -0.5f * 9.81f);
            }
            SECTION("Linear drag slows a body moving through the fluid")
            {
                Setup setup{};
                setup._fluid._buoyancy = 1.f;
                setup._bodyVelocity = { 4.f, 0.f, 0.f };
                setup._volumeMin.x = -100.f;
                setup._volumeMax.x = 100.f;
                setup._ticks = 60u;
                setup._fluid._linearDrag = 0.f;
                const auto free = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                setup._fluid._linearDrag = 2.f;
                const auto dragged = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(free._valid);
                REQUIRE(dragged._valid);
                CHECK(free._finalVelocity.x == Catch::Approx(4.f).margin(0.05f));
                CHECK(dragged._finalVelocity.x < free._finalVelocity.x - 1.f);
            }
            SECTION("Flow velocity carries a resting body along")
            {
                Setup setup{};
                setup._fluid._buoyancy = 1.f;
                setup._fluid._flowVelocity = { 2.f, 0.f, 0.f };
                // Jolt clamps drag to the body's own speed, so a body exactly at rest gets no push from the flow
                setup._bodyVelocity = { 0.1f, 0.f, 0.f };
                setup._volumeMin.x = -100.f;
                setup._volumeMax.x = 100.f;
                setup._ticks = 300u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._finalVelocity.x > 1.f);
                CHECK(result._finalVelocity.x < 2.05f);
                CHECK(result._finalPosition.x > 1.f);
            }
            SECTION("An inactive volume applies nothing and does not count")
            {
                Setup setup{};
                setup._volumeActive = false;
                setup._ticks = 60u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._activeVolumes == 0u);
                CHECK(result._buoyantImpulses == 0u);
                CHECK(result._finalVelocity.y == Catch::Approx(-9.81f).margin(0.2f));
            }
            SECTION("A flat or non-finite box applies nothing")
            {
                Setup setup{};
                setup._ticks = 10u;
                setup._volumeMax.y = setup._volumeMin.y;
                const auto flat = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(flat._valid);
                CHECK(flat._activeVolumes == 0u);
                CHECK(flat._buoyantImpulses == 0u);
                setup._volumeMax = { 5.f, std::numeric_limits<F32>::quiet_NaN(), 5.f };
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._activeVolumes == 0u);
                CHECK(result._buoyantImpulses == 0u);
            }
            SECTION("A body outside the box is unaffected")
            {
                Setup setup{};
                setup._bodyStart = { 20.f, -2.f, 0.f };
                setup._ticks = 60u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._buoyantImpulses == 0u);
                CHECK(result._finalVelocity.y == Catch::Approx(-9.81f).margin(0.2f));
            }
            SECTION("Kinematic bodies are not pushed")
            {
                Setup setup{};
                setup._kinematic = true;
                setup._bodyVelocity = { 1.f, 0.f, 0.f };
                setup._ticks = 30u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._buoyantImpulses == 0u);
                CHECK(result._finalVelocity == float3{ 1.f, 0.f, 0.f });
            }
            SECTION("A zero-length tick applies nothing")
            {
                Setup setup{};
                setup._tickUS = 0u;
                setup._ticks = 10u;
                const auto result = PhysicsJoltRayTestAccess::probeFluidVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._buoyantImpulses == 0u);
                CHECK(result._finalPosition == setup._bodyStart);
            }
        });
    }

    namespace
    {
        using CharacterBox = PhysicsJoltRayTestAccess::CharacterProbeBox;
        using CharacterSetup = PhysicsJoltRayTestAccess::CharacterProbeSetup;

        /// Flat static ground whose top is at y = 0
        CharacterBox CharacterGround()
        {
            return CharacterBox{ ._center = { 0.f, -0.5f, 0.f }, ._halfExtents = { 50.f, 0.5f, 50.f } };
        }

        constexpr F32 RAMP_START_Z = 2.f;
        constexpr F32 RAMP_HALF_LENGTH = 10.f;
        constexpr F32 RAMP_HALF_THICKNESS = 0.25f;

        /// Static ramp whose surface leaves the ground at z = RAMP_START_Z and rises towards +Z at the given angle
        CharacterBox CharacterRamp(const F32 degrees)
        {
            const F32 angle = Angle::to_RADIANS(Angle::DEGREES_F{ degrees });
            return CharacterBox
            {
                ._center = { 0.f,
                             RAMP_HALF_LENGTH * std::sin(angle) - RAMP_HALF_THICKNESS * std::cos(angle),
                             RAMP_START_Z + RAMP_HALF_LENGTH * std::cos(angle) + RAMP_HALF_THICKNESS * std::sin(angle) },
                ._halfExtents = { 5.f, RAMP_HALF_THICKNESS, RAMP_HALF_LENGTH },
                ._pitchDegrees = degrees
            };
        }

        F32 RampHeightAt(const F32 degrees, const F32 z)
        {
            return (z - RAMP_START_Z) * std::tan(Angle::to_RADIANS(Angle::DEGREES_F{ degrees }));
        }
    }

    TEST_CASE( "Character settings clamp into range and replace non-finite values", "[physics][character]" )
    {
        PhysicsCharacterSettings settings{};

        // Coverage guard: a new PhysicsCharacterSettings member breaks this binding; give it an editor field, a sanitize rule,
        // an effect test in the [character] cases, then add it here.
        [[maybe_unused]] const auto& [radius, height, maxSlope, stepHeight, floorStick, gravityScale, mass, pushStrength, shape, slideOnSteep] = settings;

        CHECK_FALSE(SanitizePhysicsCharacterSettings(settings));
        CHECK(settings == PhysicsCharacterSettings{});

        settings._radius = std::numeric_limits<F32>::quiet_NaN();
        settings._maxSlopeDegrees = 120.f;
        settings._stepHeight = -1.f;
        settings._floorStickDistance = std::numeric_limits<F32>::infinity();
        settings._gravityScale = 50.f;
        settings._mass = 0.f;
        settings._pushStrength = -5.f;
        settings._shape = static_cast<CharacterShape>(200u);
        CHECK(SanitizePhysicsCharacterSettings(settings));
        CHECK(settings._radius == Config::Physics::DEFAULT_CHARACTER_RADIUS);
        CHECK(settings._maxSlopeDegrees == Config::Physics::MAX_CHARACTER_MAX_SLOPE_DEGREES);
        CHECK(settings._stepHeight == 0.f);
        CHECK(settings._floorStickDistance == Config::Physics::DEFAULT_CHARACTER_FLOOR_STICK_DISTANCE);
        CHECK(settings._gravityScale == Config::Physics::MAX_CHARACTER_GRAVITY_SCALE);
        CHECK(settings._mass == Config::Physics::MIN_CHARACTER_MASS);
        CHECK(settings._pushStrength == 0.f);
        CHECK(settings._shape == CharacterShape::CAPSULE);
        CHECK_FALSE(SanitizePhysicsCharacterSettings(settings));

        SECTION("A capsule is at least twice its radius tall; other shapes are not")
        {
            PhysicsCharacterSettings capsule{};
            capsule._radius = 1.f;
            capsule._height = 1.f;
            CHECK(SanitizePhysicsCharacterSettings(capsule));
            CHECK(capsule._height == 2.f);

            PhysicsCharacterSettings box = capsule;
            box._shape = CharacterShape::BOX;
            box._height = 1.f;
            CHECK_FALSE(SanitizePhysicsCharacterSettings(box));
            CHECK(box._height == 1.f);
        }
    }

    namespace
    {
        using CharacterRig = PhysicsJoltRayTestAccess::CharacterRig;
        using CharacterRigSetup = PhysicsJoltRayTestAccess::CharacterRigSetup;

        constexpr U64 CHARACTER_TICK_US = 16'666u;
        constexpr F32 CHARACTER_STAND_HEIGHT = 1.8f;
        constexpr F32 CHARACTER_CROUCH_HEIGHT = 1.1f;

        /// Flat ground, a walkable ramp ahead, a steep one behind it, a step and a wall to the right and a low ceiling to the left
        vector<CharacterBox> CharacterCourse()
        {
            CharacterBox steep = CharacterRamp(60.f);
            steep._center.x -= 14.f;
            return
            {
                CharacterGround(),
                CharacterRamp(30.f),
                steep,
                CharacterBox{ ._center = { 9.f, -0.7f, -6.f }, ._halfExtents = { 3.f, 1.f, 5.f } },
                CharacterBox{ ._center = { 14.f, 1.5f, -6.f }, ._halfExtents = { 0.5f, 1.5f, 5.f } },
                CharacterBox{ ._center = { -8.f, 1.9f, -6.f }, ._halfExtents = { 3.f, 0.5f, 3.f } }
            };
        }

        struct CharacterCommand
        {
            float3 _walk{};
            bool _jump = false;
            bool _crouch = false;
        };

        /// A 600-tick tour of the course: up and off the ramp, over the step into the wall, under the ceiling, onto the steep ramp
        CharacterCommand CourseCommand(const U32 tick)
        {
            CharacterCommand command{};
            command._jump = tick % 97u == 40u;
            command._crouch = tick >= 260u && tick < 400u;
            if (tick < 90u)       { command._walk = { 0.5f, 0.f, 6.f }; }
            else if (tick < 180u) { command._walk = { 1.f, 0.f, -9.f }; }
            else if (tick < 250u) { command._walk = { 9.f, 0.f, 0.f }; }
            else if (tick < 400u) { command._walk = { -9.f, 0.f, 0.f }; }
            else                  { command._walk = { -2.f, 0.f, 7.f }; }
            return command;
        }

        /// What a game does before a step: ask for a height, a horizontal velocity and maybe a jump
        void ApplyCommand(CharacterControllerComponent& controller, const CharacterCommand& command)
        {
            PhysicsCharacterSettings settings = controller.settings();
            settings._height = command._crouch ? CHARACTER_CROUCH_HEIGHT : CHARACTER_STAND_HEIGHT;
            controller.settings(settings);

            float3 velocity = controller.velocity();
            velocity.x = command._walk.x;
            velocity.z = command._walk.z;
            if (command._jump && controller.isOnGround())
            {
                velocity.y = 5.f;
            }
            controller.velocity(velocity);
        }

        /// Bit-exact outcome of one tick
        struct CharacterTick
        {
            std::array<U32, 12> _bits{};
            bool operator==(const CharacterTick& other) const = default;
        };

        CharacterTick ObserveTick(CharacterRig& rig)
        {
            const CharacterControllerComponent& controller = rig.controller();
            // Not the node's position: write-back skips changes too small to matter
            PhysicsCharacterState state{};
            REQUIRE(controller.saveState(state));
            const float3& position = state._position;
            const auto bits = [](const F32 value) { return std::bit_cast<U32>(value); };
            return CharacterTick{ ._bits =
            {
                bits(position.x), bits(position.y), bits(position.z),
                bits(controller.velocity().x), bits(controller.velocity().y), bits(controller.velocity().z),
                bits(controller.groundNormal().x), bits(controller.groundNormal().y), bits(controller.groundNormal().z),
                bits(controller.appliedSettings()._height),
                to_U32(controller.groundState()),
                controller.shapeChangeRejected() ? 1u : 0u
            } };
        }

        void StepCourse(CharacterRig& rig, const U32 tick)
        {
            ApplyCommand(rig.controller(), CourseCommand(tick));
            REQUIRE(rig.controller().step(CHARACTER_TICK_US));
        }
    }

    TEST_CASE( "A character stepped on demand moves as the physics step would move it", "[physics][jolt][character]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            constexpr U32 TICKS = 600u;
            const auto run = [&](const CharacterStepMode mode)
            {
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{ ._stepMode = mode } });
                vector<CharacterTick> trace;
                for (U32 tick = 0u; tick < TICKS; ++tick)
                {
                    ApplyCommand(rig.controller(), CourseCommand(tick));
                    CHECK(rig.controller().step(CHARACTER_TICK_US) == (mode == CharacterStepMode::ON_DEMAND));
                    const CharacterTick stepped = ObserveTick(rig);
                    rig.frameStart();
                    rig.physicsTick(CHARACTER_TICK_US);
                    trace.push_back(ObserveTick(rig));
                    if (mode == CharacterStepMode::ON_DEMAND)
                    {
                        // Neither the frame nor the physics step moves it again
                        REQUIRE(trace.back() == stepped);
                    }
                }
                return trace;
            };

            const vector<CharacterTick> automatic = run(CharacterStepMode::PHYSICS_STEP);
            const vector<CharacterTick> onDemand = run(CharacterStepMode::ON_DEMAND);
            U32 firstDifference = 0u;
            while (firstDifference < TICKS && automatic[firstDifference] == onDemand[firstDifference])
            {
                ++firstDifference;
            }
            CHECK(firstDifference == TICKS);

            // The tour has to visit what makes stepping stateful
            std::array<U32, to_base(CharacterGroundState::COUNT)> visits{};
            U32 blocked = 0u;
            for (const CharacterTick& tick : onDemand)
            {
                ++visits[tick._bits[10]];
                blocked += tick._bits[11];
            }
            CHECK(visits[to_base(CharacterGroundState::ON_GROUND)] > 0u);
            CHECK(visits[to_base(CharacterGroundState::ON_STEEP_GROUND)] > 0u);
            CHECK(visits[to_base(CharacterGroundState::IN_AIR)] > 0u);
            CHECK(blocked > 0u);
        });
    }

    TEST_CASE( "Restoring a saved character replays the same ticks", "[physics][jolt][character]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            constexpr U32 TICKS = 600u;
            constexpr U32 REPLAYED_TICKS = 20u;

            SECTION("A state saved in this process continues bit for bit")
            {
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{} });
                vector<PhysicsCharacterState> states(TICKS);
                vector<CharacterTick> trace;
                for (U32 tick = 0u; tick < TICKS; ++tick)
                {
                    REQUIRE(rig.controller().saveState(states[tick]));
                    REQUIRE(states[tick].isExact());
                    StepCourse(rig, tick);
                    trace.push_back(ObserveTick(rig));
                }

                U32 differences = 0u;
                for (U32 start = 0u; start + REPLAYED_TICKS <= TICKS; ++start)
                {
                    REQUIRE(rig.controller().restoreState(states[start]));
                    for (U32 tick = start; tick < start + REPLAYED_TICKS; ++tick)
                    {
                        StepCourse(rig, tick);
                        differences += ObserveTick(rig) == trace[tick] ? 0u : 1u;
                    }
                }
                CHECK(differences == 0u);
            }
            SECTION("A state without contacts is exact on walkable ground and in the air, and close against steep ground")
            {
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{} });
                vector<PhysicsCharacterState> states(TICKS);
                for (U32 tick = 0u; tick < TICKS; ++tick)
                {
                    REQUIRE(rig.controller().saveState(states[tick]));
                    StepCourse(rig, tick);
                }

                F32 largestError = 0.f;
                U32 inexactAwayFromSteepGround = 0u;
                for (U32 start = 0u; start + REPLAYED_TICKS < TICKS; ++start)
                {
                    PhysicsCharacterState received = states[start];
                    received.makePortable();
                    CHECK_FALSE(received.isExact());
                    REQUIRE(rig.controller().restoreState(received));
                    for (U32 tick = start; tick < start + REPLAYED_TICKS; ++tick)
                    {
                        StepCourse(rig, tick);
                    }
                    const F32 error = (rig.nodePosition() - states[start + REPLAYED_TICKS]._position).length();
                    largestError = std::max(largestError, error);
                    const bool usesContacts = received._groundState == CharacterGroundState::ON_STEEP_GROUND || received._groundState == CharacterGroundState::NOT_SUPPORTED;
                    inexactAwayFromSteepGround += error > 0.f && !usesContacts ? 1u : 0u;
                }
                CHECK(inexactAwayFromSteepGround == 0u);
                CHECK(largestError < 0.1f);
            }
            SECTION("Contacts that cannot be trusted are searched for again")
            {
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{} });
                vector<PhysicsCharacterState> states(TICKS);
                for (U32 tick = 0u; tick < TICKS; ++tick)
                {
                    REQUIRE(rig.controller().saveState(states[tick]));
                    StepCourse(rig, tick);
                }

                const auto replay = [&](const PhysicsCharacterState& state, const U32 start)
                {
                    REQUIRE(rig.controller().restoreState(state));
                    vector<CharacterTick> trace;
                    for (U32 tick = start; tick < start + REPLAYED_TICKS; ++tick)
                    {
                        StepCourse(rig, tick);
                        trace.push_back(ObserveTick(rig));
                    }
                    return trace;
                };

                // A start where the contacts matter, so that using them and searching for them again can be told apart
                U32 start = 0u;
                vector<CharacterTick> exact;
                vector<CharacterTick> rebuilt;
                for (; start + REPLAYED_TICKS <= TICKS; ++start)
                {
                    PhysicsCharacterState portable = states[start];
                    portable.makePortable();
                    exact   = replay(states[start], start);
                    rebuilt = replay(portable, start);
                    if (exact != rebuilt)
                    {
                        break;
                    }
                }
                REQUIRE(exact != rebuilt);

                // Neither good contacts nor none at all count as rejected
                CHECK(rig.contactRejects() == 0u);

                const PhysicsCharacterState& good = states[start];
                const auto isRejected = [&](const auto& damage)
                {
                    PhysicsCharacterState state = good;
                    damage(state._contacts);
                    const U32 rejects = rig.contactRejects();
                    return replay(state, start) == rebuilt && rig.contactRejects() == rejects + 1u;
                };

                const U32 byteCount = good._contacts._byteCount;
                for (const U32 truncated : { 1u, byteCount / 2u, byteCount - 1u })
                {
                    CAPTURE(truncated);
                    CHECK(isRejected([truncated](PhysicsCharacterContacts& contacts) { contacts._byteCount = truncated; }));
                }
                for (const U32 tooMany : { byteCount + 1u, to_U32(good._contacts._bytes.size()) + 1u, std::numeric_limits<U32>::max() })
                {
                    CAPTURE(tooMany);
                    CHECK(isRejected([tooMany](PhysicsCharacterContacts& contacts) { contacts._byteCount = tooMany; }));
                }
                CHECK(isRejected([](PhysicsCharacterContacts& contacts) { contacts._bytes.fill(Byte{ 0xFFu }); }));
                CHECK(isRejected([](PhysicsCharacterContacts& contacts) { contacts._bytes.fill(Byte{ 0u }); }));
                U32 acceptedFlips = 0u;
                for (U32 i = 0u; i < byteCount; ++i)
                {
                    acceptedFlips += isRejected([i](PhysicsCharacterContacts& contacts) { contacts._bytes[i] ^= Byte{ 0x10u }; }) ? 0u : 1u;
                }
                CHECK(acceptedFlips == 0u);
                CHECK(isRejected([](PhysicsCharacterContacts& contacts) { ++contacts._layout; }));
                CHECK(isRejected([](PhysicsCharacterContacts& contacts) { ++contacts._worldID; }));

                // None of it wore off on the character
                const U32 rejects = rig.contactRejects();
                CHECK(replay(good, start) == exact);
                CHECK(rig.contactRejects() == rejects);
            }
            SECTION("Saving over a longer state leaves nothing of it behind")
            {
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{} });
                StepCourse(rig, 0u);
                PhysicsCharacterState fresh{};
                REQUIRE(rig.controller().saveState(fresh));
                REQUIRE(fresh.isExact());
                REQUIRE(fresh._contacts._byteCount < fresh._contacts._bytes.size());
                PhysicsCharacterState reused{};
                reused._contacts._bytes.fill(Byte{ 0xFFu });
                REQUIRE(rig.controller().saveState(reused));
                CHECK(reused._contacts._byteCount == fresh._contacts._byteCount);
                CHECK(reused._contacts._bytes == fresh._contacts._bytes);
            }
            SECTION("A state saved on a body that is gone falls to the ground below")
            {
                const CharacterBox platform{ ._center = { 0.f, 1.f, 0.f }, ._halfExtents = { 1.f, 1.f, 1.f } };
                CharacterRig rig(jolt, { CharacterGround(), platform }, { CharacterRigSetup{ ._start = { 0.f, 2.f, 0.f } } });
                StepCourse(rig, 0u);
                REQUIRE(rig.controller().isOnGround());
                PhysicsCharacterState state{};
                REQUIRE(rig.controller().saveState(state));
                REQUIRE(state.isExact());

                rig.removeBox(1u);
                REQUIRE(rig.controller().restoreState(state));
                rig.controller().velocity(VECTOR3_ZERO);
                REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                CHECK(rig.controller().groundState() == CharacterGroundState::IN_AIR);
                for (U32 tick = 0u; tick < 90u; ++tick)
                {
                    rig.controller().velocity({ 0.f, rig.controller().velocity().y, 0.f });
                    REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                }
                CHECK(rig.controller().isOnGround());
                CHECK(rig.nodePosition().y == Catch::Approx(0.f).margin(0.05f));
            }
            SECTION("A state with more contacts than fit is saved without them")
            {
                vector<CharacterBox> tiles;
                for (I32 x = -5; x <= 5; ++x)
                {
                    for (I32 z = -5; z <= 5; ++z)
                    {
                        tiles.push_back(CharacterBox{ ._center = { x * 0.15f, -0.5f, z * 0.15f }, ._halfExtents = { 0.07f, 0.5f, 0.07f } });
                    }
                }
                PhysicsCharacterSettings settings{};
                settings._shape = CharacterShape::BOX;
                settings._radius = 0.6f;
                CharacterRig rig(jolt, tiles, { CharacterRigSetup{ ._settings = settings } });
                for (U32 tick = 0u; tick < 5u; ++tick)
                {
                    rig.controller().velocity(VECTOR3_ZERO);
                    REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                }
                REQUIRE(rig.controller().isOnGround());
                PhysicsCharacterState state{};
                const U32 overflows = rig.contactOverflows();
                REQUIRE(rig.controller().saveState(state));
                CHECK_FALSE(state.isExact());
                CHECK(rig.contactOverflows() == overflows + 1u);
                REQUIRE(rig.controller().restoreState(state));
                REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                CHECK(rig.controller().isOnGround());
            }
            SECTION("The node, the component and the ray target follow the restored state")
            {
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{} });
                PhysicsCharacterState saved{};
                REQUIRE(rig.controller().saveState(saved));
                for (U32 tick = 0u; tick < 60u; ++tick)
                {
                    CharacterCommand command = CourseCommand(tick);
                    command._crouch = true;
                    ApplyCommand(rig.controller(), command);
                    REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                }
                REQUIRE(rig.nodePosition().z > 3.f);
                REQUIRE(rig.controller().appliedSettings()._height == CHARACTER_CROUCH_HEIGHT);

                REQUIRE(rig.controller().restoreState(saved));
                CHECK(rig.nodePosition() == saved._position);
                CHECK(rig.controller().velocity() == saved._velocity);
                CHECK(rig.controller().settings() == saved._settings);
                CHECK(rig.controller().appliedSettings()._height == CHARACTER_STAND_HEIGHT);

                Ray ray{};
                ray._origin = { 0.f, 20.f, 0.f, 1.f };
                ray._direction = { 0.f, -1.f, 0.f, 0.f };
                PhysicsRayQueryScratch scratch;
                vector<SGNRayResult> hits;
                REQUIRE(jolt.intersect(ray, { 0.f, 19.f }, hits, scratch) == PhysicsQueryStatus::EXECUTED);
                REQUIRE(hits.size() == 1u);
                CHECK(hits.front().sgnGUID == rig.nodeGUID());
            }
            SECTION("A malformed state is refused")
            {
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{} });
                PhysicsCharacterState state{};
                REQUIRE(rig.controller().saveState(state));
                const CharacterTick before = ObserveTick(rig);
                PhysicsCharacterState broken = state;
                broken._position.y = std::numeric_limits<F32>::quiet_NaN();
                CHECK_FALSE(rig.controller().restoreState(broken));
                broken = state;
                broken._groundState = CharacterGroundState::COUNT;
                CHECK_FALSE(rig.controller().restoreState(broken));
                CHECK(ObserveTick(rig) == before);
            }
        });
    }

    TEST_CASE( "A height change belongs to a tick at every frame rate", "[physics][jolt][character]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            constexpr U32 TICKS = 90u;
            constexpr U32 CROUCH_TICK = 31u;
            constexpr U32 STAND_TICK = 62u;

            const auto run = [&](const U32 framesPerSecond)
            {
                CharacterRig rig(jolt, { CharacterGround() }, { CharacterRigSetup{} });
                vector<CharacterTick> trace;
                U64 elapsedUS = 0u;
                for (U32 frame = 1u; trace.size() < TICKS; ++frame)
                {
                    rig.frameStart();
                    for (const U64 frameEndUS = Time::SecondsToMicroseconds<U64>(1u) * frame / framesPerSecond;
                         elapsedUS + CHARACTER_TICK_US <= frameEndUS && trace.size() < TICKS;
                         elapsedUS += CHARACTER_TICK_US)
                    {
                        const U32 tick = to_U32(trace.size());
                        ApplyCommand(rig.controller(), { ._walk = { 3.f, 0.f, 0.f }, ._crouch = tick >= CROUCH_TICK && tick < STAND_TICK });
                        REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                        trace.push_back(ObserveTick(rig));
                        rig.physicsTick(CHARACTER_TICK_US);
                    }
                }
                return trace;
            };

            const vector<CharacterTick> reference = run(60u);
            for (U32 tick = 0u; tick < TICKS; ++tick)
            {
                CAPTURE(tick);
                const F32 expected = tick >= CROUCH_TICK && tick < STAND_TICK ? CHARACTER_CROUCH_HEIGHT : CHARACTER_STAND_HEIGHT;
                CHECK(std::bit_cast<F32>(reference[tick]._bits[9]) == expected);
            }
            CHECK(run(30u) == reference);
            CHECK(run(144u) == reference);

            SECTION("A frame start leaves the pending height of an on-demand character alone, applySettings does not")
            {
                CharacterRig rig(jolt, { CharacterGround() }, { CharacterRigSetup{} });
                ApplyCommand(rig.controller(), { ._crouch = true });
                rig.frameStart();
                CHECK(rig.controller().appliedSettings()._height == CHARACTER_STAND_HEIGHT);
                CHECK(rig.controller().applySettings());
                CHECK(rig.controller().appliedSettings()._height == CHARACTER_CROUCH_HEIGHT);
            }
            SECTION("applySettings reports a blocked stand-up")
            {
                PhysicsCharacterSettings crouched{};
                crouched._height = CHARACTER_CROUCH_HEIGHT;
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{ ._settings = crouched, ._start = { -8.f, 0.f, -6.f } } });
                ApplyCommand(rig.controller(), {});
                CHECK_FALSE(rig.controller().applySettings());
                CHECK(rig.controller().shapeChangeRejected());
                CHECK(rig.controller().appliedSettings()._height == CHARACTER_CROUCH_HEIGHT);
            }

            SECTION("A height that was asked for but not tried yet is not refused after a restore")
            {
                CharacterRig rig(jolt, { CharacterGround() }, { CharacterRigSetup{} });
                ApplyCommand(rig.controller(), { ._crouch = true });

                PhysicsCharacterState waiting{};
                REQUIRE(rig.controller().saveState(waiting));
                REQUIRE(rig.controller().restoreState(waiting));
                CHECK_FALSE(rig.controller().shapeChangeRejected());
                CHECK(rig.controller().applySettings());
                CHECK(rig.controller().appliedSettings()._height == CHARACTER_CROUCH_HEIGHT);
            }
            SECTION("Giving up a refused stand-up after a restore clears the refusal")
            {
                PhysicsCharacterSettings crouched{};
                crouched._height = CHARACTER_CROUCH_HEIGHT;
                CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{ ._settings = crouched, ._start = { -8.f, 0.f, -6.f } } });
                CharacterControllerComponent& controller = rig.controller();
                ApplyCommand(controller, {});
                REQUIRE_FALSE(controller.applySettings());

                PhysicsCharacterState refused{};
                REQUIRE(controller.saveState(refused));
                REQUIRE(controller.restoreState(refused));
                REQUIRE(controller.shapeChangeRejected());

                controller.settings(controller.appliedSettings());
                CHECK(controller.applySettings());
                CHECK_FALSE(controller.shapeChangeRejected());
            }
        });
    }

    TEST_CASE( "Characters pass through ignored nodes and characters without a body", "[physics][jolt][character]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            const auto walkInto = [&](const bool ignore, const bool innerBody)
            {
                CharacterRig rig(jolt, { CharacterGround() }, { CharacterRigSetup{}, CharacterRigSetup{ ._start = { 2.f, 0.f, 0.f }, ._innerBody = innerBody } });
                if (ignore)
                {
                    const std::array<I64, 1> ignored{ rig.nodeGUID(1u) };
                    REQUIRE(rig.controller().ignoredNodes(ignored));
                }
                for (U32 tick = 0u; tick < 60u; ++tick)
                {
                    rig.controller().velocity({ 4.f, 0.f, 0.f });
                    REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                }
                return rig.nodePosition().x;
            };

            CHECK(walkInto(false, true) < 1.6f);
            CHECK(walkInto(true, true) == Catch::Approx(4.f).margin(0.05f));
            CHECK(walkInto(false, false) == Catch::Approx(4.f).margin(0.05f));

            SECTION("A character without an inner body adds no body and still stands")
            {
                CharacterRig rig(jolt, { CharacterGround() }, { CharacterRigSetup{ ._start = { 0.f, 0.2f, 0.f }, ._innerBody = false } });
                CHECK(rig.bodyCount() == 1u);
                for (U32 tick = 0u; tick < 30u; ++tick)
                {
                    ApplyCommand(rig.controller(), { ._crouch = tick > 10u });
                    REQUIRE(rig.controller().step(CHARACTER_TICK_US));
                }
                CHECK(rig.controller().isOnGround());
                CHECK(rig.controller().appliedSettings()._height == CHARACTER_CROUCH_HEIGHT);
            }
            SECTION("A list that is too long is refused and the old one kept")
            {
                CharacterRig rig(jolt, { CharacterGround() }, { CharacterRigSetup{} });
                const std::array<I64, 1> one{ 7 };
                REQUIRE(rig.controller().ignoredNodes(one));
                const std::array<I64, Config::Physics::MAX_CHARACTER_IGNORED_NODES + 1u> tooMany{};
                CHECK_FALSE(rig.controller().ignoredNodes(tooMany));
                REQUIRE(rig.controller().ignoredNodes().size() == 1u);
                CHECK(rig.controller().ignoredNodes().front() == 7);
                CHECK(rig.controller().ignoredNodes(std::span<const I64>{}));
                CHECK(rig.controller().ignoredNodes().empty());
            }
        });
    }

    TEST_CASE( "Stepping, crouching, saving and restoring a character does not allocate", "[physics][jolt][character]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            CharacterRig rig(jolt, CharacterCourse(), { CharacterRigSetup{} });
            CharacterControllerComponent& controller = rig.controller();
            PhysicsCharacterState start{};
            PhysicsCharacterState state{};
            REQUIRE(controller.saveState(start));

            U32 failures = 0u;
            const auto tour = [&]()
            {
                failures += controller.restoreState(start) ? 0u : 1u;
                for (U32 tick = 0u; tick < 600u; ++tick)
                {
                    ApplyCommand(controller, CourseCommand(tick));
                    failures += controller.saveState(state) ? 0u : 1u;
                    failures += controller.step(CHARACTER_TICK_US) ? 0u : 1u;
                    failures += controller.restoreState(state) ? 0u : 1u;
                    failures += controller.step(CHARACTER_TICK_US) ? 0u : 1u;
                }
            };
            // The first tour builds the crouched shape and grows Jolt's contact list to its working size
            tour();

            Attorney::AllocationTrackerTest::ResetSession();
            SCOPE_EXIT { Attorney::AllocationTrackerTest::ResetSession(); };
            U64 joltAllocations = 0u;
            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            {
                const PhysicsJoltRayTestAccess::JoltAllocationCounter counter;
                tour();
                joltAllocations = counter.count();
            }
            const Memory::FrameAllocationSnapshot engine = Attorney::AllocationTrackerTest::EndMidFrameTracking();

            CHECK(failures == 0u);
            CHECK(joltAllocations == 0u);
            if (epoch != 0u)
            {
                CHECK(engine._disallowed._count == 0u);
            }
        });
    }

    TEST_CASE( "Character controllers stand, walk, climb and collide", "[physics][jolt][character]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            SECTION("Every setting has an editor field, plus the read-only ground state")
            {
                CharacterSetup setup{};
                setup._ticks = 0u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                const vector<string> expected
                {
                    "Shape", "Radius", "Height", "Max slope", "Step height", "Floor stick distance",
                    "Slide on steep", "Gravity scale", "Mass", "Push strength", "Ground state"
                };
                CHECK(result._editorFieldNames == expected);
            }
            SECTION("Every shape lands and stands on flat ground with its feet at the node origin")
            {
                for (U8 shape = 0u; shape < to_U8(CharacterShape::COUNT); ++shape)
                {
                    CAPTURE(CharacterShapeName(static_cast<CharacterShape>(shape)));
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround() };
                    setup._settings._shape = static_cast<CharacterShape>(shape);
                    setup._start = { 0.f, 0.5f, 0.f };
                    const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                    REQUIRE(result._valid);
                    CHECK(result._groundState == CharacterGroundState::ON_GROUND);
                    CHECK(result._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
                    CHECK(std::abs(result._finalVelocity.y) < 0.05f);
                    CHECK(result._finalPosition.x == Catch::Approx(0.f).margin(0.01f));
                }
            }
            SECTION("The inner body uses one body slot, is hit by rays, and leaves with the character")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._ticks = 10u;
                setup._nodeBackedQuery = true;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._bodiesAdded == 1);
                CHECK(result._bodiesLeftBehind == 0);
                CHECK(result._charactersCounted == 1u);
                CHECK(result._rayHitsCharacter);
                CHECK(result._publicRayQueryExecuted);
                CHECK(result._queryNodeGUID != -1);
                CHECK(result._queryHitGUID == result._queryNodeGUID);
                // The inner body is the shape at 90% size about its centre, so its top is 95% of the height
                CHECK(result._rayHitHeight == Catch::Approx(0.95f * Config::Physics::DEFAULT_CHARACTER_HEIGHT).margin(0.05f));
            }
            SECTION("Height sets the shape's top")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._settings._height = 1.f;
                setup._ticks = 10u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._rayHitHeight == Catch::Approx(0.95f).margin(0.05f));
            }
            SECTION("Walking on flat ground follows the requested velocity")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._walkVelocity = { 2.f, 0.f, 0.f };
                setup._ticks = 60u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._finalPosition.x == Catch::Approx(4.f).margin(0.1f));
                CHECK(result._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
                CHECK(result._finalVelocity.x == Catch::Approx(2.f).margin(0.05f));
                CHECK(result._ticksUnsupported == 0u);
            }
            SECTION("Radius keeps the character away from a wall")
            {
                for (const F32 radius : { 0.3f, 0.6f })
                {
                    CAPTURE(radius);
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 3.f, 1.5f, 0.f }, ._halfExtents = { 0.5f, 1.5f, 5.f } } };
                    setup._settings._radius = radius;
                    setup._walkVelocity = { 2.f, 0.f, 0.f };
                    setup._ticks = 60u;
                    const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                    REQUIRE(result._valid);
                    CHECK(result._finalPosition.x == Catch::Approx(2.5f - radius).margin(0.05f));
                }
            }
            SECTION("Steps up to Step height are walked up; higher ones block")
            {
                const auto walkIntoStep = [&](const F32 stepTop, const F32 stepHeight)
                {
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 4.f, stepTop - 1.f, 0.f }, ._halfExtents = { 3.f, 1.f, 5.f } } };
                    setup._settings._stepHeight = stepHeight;
                    setup._walkVelocity = { 2.f, 0.f, 0.f };
                    setup._ticks = 60u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto climbed = walkIntoStep(0.3f, 0.4f);
                REQUIRE(climbed._valid);
                CHECK(climbed._finalPosition.y == Catch::Approx(0.3f).margin(0.05f));
                CHECK(climbed._finalPosition.x > 2.f);

                const auto tooHigh = walkIntoStep(0.6f, 0.4f);
                REQUIRE(tooHigh._valid);
                CHECK(tooHigh._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
                CHECK(tooHigh._finalPosition.x < 1.f);

                const auto stairsOff = walkIntoStep(0.3f, 0.f);
                REQUIRE(stairsOff._valid);
                CHECK(stairsOff._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
                CHECK(stairsOff._finalPosition.x < 1.f);
            }
            SECTION("Max slope decides which ramps can be walked up")
            {
                const auto walkUp = [&](const F32 rampDegrees, const F32 maxSlope)
                {
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround(), CharacterRamp(rampDegrees) };
                    setup._settings._maxSlopeDegrees = maxSlope;
                    setup._walkVelocity = { 0.f, 0.f, 3.f };
                    setup._ticks = 90u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto gentle = walkUp(30.f, 50.f);
                REQUIRE(gentle._valid);
                CHECK(gentle._finalPosition.y > 2.f);
                CHECK(gentle._finalPosition.y == Catch::Approx(RampHeightAt(30.f, gentle._finalPosition.z)).margin(0.1f));

                const auto steep = walkUp(60.f, 50.f);
                REQUIRE(steep._valid);
                CHECK(steep._maxHeight < 0.5f);

                const auto allowed = walkUp(30.f, 20.f);
                REQUIRE(allowed._valid);
                CHECK(allowed._maxHeight < 0.5f);
            }
            SECTION("Slide on steep decides whether gravity pulls the character down a steep ramp")
            {
                const F32 startZ = 6.f;
                const auto standOnSteep = [&](const bool slide)
                {
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround(), CharacterRamp(60.f) };
                    setup._settings._slideOnSteep = slide;
                    setup._start = { 0.f, RampHeightAt(60.f, startZ) + 0.05f, startZ };
                    setup._ticks = 60u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto sliding = standOnSteep(true);
                REQUIRE(sliding._valid);
                // The probe keeps only the published vertical velocity, which is now the slope-projected motion actually
                // achieved rather than an unbounded gravity accumulation, so the slide settles at a terminal speed
                CHECK(sliding._finalPosition.y < RampHeightAt(60.f, startZ) - 1.f);

                const auto holding = standOnSteep(false);
                REQUIRE(holding._valid);
                CHECK(holding._groundState == CharacterGroundState::ON_STEEP_GROUND);
                CHECK(holding._finalPosition.y > RampHeightAt(60.f, startZ) - 0.3f);
            }
            SECTION("A character standing still on a walkable slope stays put")
            {
                for (const F32 degrees : { 10.f, 20.f, 35.f })
                {
                    const F32 startZ = 6.f;
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround(), CharacterRamp(degrees) };
                    setup._start = { 0.f, RampHeightAt(degrees, startZ) + 0.05f, startZ };
                    setup._ticks = 300u;
                    const auto standing = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                    REQUIRE(standing._valid);
                    INFO("ramp " << degrees << " degrees, final z " << standing._finalPosition.z);
                    CHECK(standing._groundState == CharacterGroundState::ON_GROUND);
                    CHECK(std::abs(standing._finalPosition.z - startZ) < 0.02f);
                }
            }
            SECTION("Floor stick distance keeps a fast character on descending ground")
            {
                const F32 startZ = 17.f;
                const auto runDown = [&](const F32 stickDistance)
                {
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround(), CharacterRamp(30.f) };
                    setup._settings._floorStickDistance = stickDistance;
                    setup._start = { 0.f, RampHeightAt(30.f, startZ) + 0.05f, startZ };
                    setup._walkVelocity = { 0.f, 0.f, -10.f };
                    setup._ticks = 30u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto stuck = runDown(Config::Physics::DEFAULT_CHARACTER_FLOOR_STICK_DISTANCE);
                REQUIRE(stuck._valid);
                CHECK(stuck._ticksUnsupported <= 1u);

                const auto loose = runDown(0.f);
                REQUIRE(loose._valid);
                CHECK(loose._ticksUnsupported >= 10u);
            }
            SECTION("Gravity scale changes how fast the character falls")
            {
                const auto fall = [&](const F32 scale)
                {
                    CharacterSetup setup{};
                    setup._settings._gravityScale = scale;
                    setup._start = { 0.f, 10.f, 0.f };
                    setup._ticks = 15u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto floating = fall(0.f);
                REQUIRE(floating._valid);
                CHECK(floating._finalPosition.y == Catch::Approx(10.f).margin(0.001f));
                CHECK(floating._groundState == CharacterGroundState::IN_AIR);

                const auto normal = fall(1.f);
                const auto doubled = fall(2.f);
                REQUIRE(normal._valid);
                REQUIRE(doubled._valid);
                CHECK(normal._finalVelocity.y == Catch::Approx(-9.81f * 0.5f).margin(0.2f));
                CHECK(doubled._finalVelocity.y == Catch::Approx(-9.81f).margin(0.4f));
            }
            SECTION("A jump leaves the ground and lands again")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._jumpSpeed = 5.f;
                setup._ticks = 60u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                // v^2 / 2g = 1.27 m
                CHECK(result._maxHeight == Catch::Approx(25.f / (2.f * 9.81f)).margin(0.15f));
                CHECK(result._groundState == CharacterGroundState::ON_GROUND);
                CHECK(result._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
            }
            SECTION("Push strength decides whether a dynamic box is pushed")
            {
                const auto push = [&](const F32 strength)
                {
                    CharacterSetup setup{};
                    // Taller than Step height plus the capsule's rounded bottom, so the character cannot climb over it
                    setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 1.5f, 0.5f, 0.f }, ._halfExtents = { 0.25f, 0.5f, 0.25f }, ._dynamic = true } };
                    setup._settings._pushStrength = strength;
                    setup._walkVelocity = { 2.f, 0.f, 0.f };
                    setup._ticks = 60u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto strong = push(5000.f);
                REQUIRE(strong._valid);
                CHECK(strong._dynamicBoxEnd.x > strong._dynamicBoxStart.x + 1.f);

                const auto weak = push(0.f);
                REQUIRE(weak._valid);
                CHECK(weak._dynamicBoxEnd.x == Catch::Approx(weak._dynamicBoxStart.x).margin(0.05f));
                CHECK(weak._finalPosition.x < 1.3f);
            }
            SECTION("Mass presses down the body the character stands on")
            {
                const auto standOnRaft = [&](const F32 mass)
                {
                    CharacterSetup setup{};
                    // A 1000 kg raft floating at buoyancy 1.1 can carry about 100 kg before it sinks
                    setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 0.f, 2.f, 0.f }, ._halfExtents = { 1.f, 0.25f, 1.f }, ._dynamic = true } };
                    setup._hasFluid = true;
                    setup._fluidMin = { -5.f, 0.f, -5.f };
                    setup._fluidMax = { 5.f, 3.f, 5.f };
                    setup._fluid._linearDrag = Config::Physics::MAX_FLUID_DRAG;
                    setup._settings._mass = mass;
                    setup._start = { 0.f, 2.3f, 0.f };
                    setup._ticks = 150u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto light = standOnRaft(Config::Physics::DEFAULT_CHARACTER_MASS);
                const auto heavy = standOnRaft(2000.f);
                REQUIRE(light._valid);
                REQUIRE(heavy._valid);
                CHECK(light._dynamicBoxEnd.y > heavy._dynamicBoxEnd.y + 0.5f);
            }
            SECTION("The submerged fraction is the share of the height under the water surface")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._hasFluid = true;
                setup._fluidMin = { -5.f, -1.f, -5.f };
                setup._fluidMax = { 5.f, 0.9f, 5.f };
                setup._ticks = 10u;
                const auto wading = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(wading._valid);
                CHECK(wading._submergedFraction == Catch::Approx(0.5f).margin(0.02f));

                setup._fluidMax.y = 5.f;
                const auto under = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(under._valid);
                CHECK(under._submergedFraction == 1.f);

                setup._start = { 10.f, 0.f, 0.f };
                const auto dry = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(dry._valid);
                CHECK(dry._submergedFraction == 0.f);
            }
            SECTION("A node moved away from the controller's last position teleports the character")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._ticks = 10u;
                setup._teleport = true;
                setup._teleportTo = { 3.f, 0.5f, -2.f };
                setup._ticksAfterChange = 20u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._teleported);
                CHECK(result._finalPosition.x == Catch::Approx(3.f).margin(0.01f));
                CHECK(result._finalPosition.z == Catch::Approx(-2.f).margin(0.01f));
                CHECK(result._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
            }
            SECTION("Writing the position back into the node does not read back as a teleport")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._sceneNode = true;
                setup._walkVelocity = { 2.f, 0.f, 0.f };
                setup._ticks = 30u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._nodeTeleports == 0u);
                CHECK(result._finalPosition.x == Catch::Approx(2.f).margin(0.1f));
            }
            SECTION("A moving kinematic platform carries the character once, parented to it or not")
            {
                const auto ride = [&](const bool parented)
                {
                    CharacterSetup setup{};
                    setup._boxes = { CharacterBox{ ._center = { 0.f, -0.25f, 0.f }, ._halfExtents = { 3.f, 0.25f, 3.f }, ._velocity = { 1.f, 0.f, 0.f } } };
                    setup._sceneNode = parented;
                    setup._parentedToKinematicBox = parented;
                    setup._ticks = 30u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                for (const bool parented : { false, true })
                {
                    const auto result = ride(parented);
                    REQUIRE(result._valid);
                    CHECK(result._kinematicBoxEnd.x == Catch::Approx(1.f).margin(0.01f));
                    CHECK(result._finalPosition.x == Catch::Approx(result._kinematicBoxEnd.x).margin(0.05f));
                    CHECK(result._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
                    CHECK(result._groundState == CharacterGroundState::ON_GROUND);
                    CHECK(result._finalVelocity.x == Catch::Approx(0.f).margin(0.05f));
                    CHECK((result._nodeTeleports > 0u) == parented);
                }
            }
            SECTION("A taller shape that would overlap the ceiling is rejected and the old one kept")
            {
                CharacterSetup setup{};
                setup._settings._height = 0.9f;
                setup._changedSettings = setup._settings;
                setup._changedSettings._height = 1.8f;
                setup._changeSettings = true;
                setup._ticks = 10u;
                setup._ticksAfterChange = 5u;

                setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 0.f, 1.7f, 0.f }, ._halfExtents = { 5.f, 0.5f, 5.f } } };
                const auto blocked = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(blocked._valid);
                CHECK(blocked._shapeChangeRejected);
                CHECK(blocked._finalPosition.y == Catch::Approx(0.f).margin(0.05f));

                setup._boxes = { CharacterGround() };
                const auto open = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(open._valid);
                CHECK_FALSE(open._shapeChangeRejected);
                CHECK(open._rayHitHeight == Catch::Approx(0.95f * 1.8f).margin(0.05f));
            }
            SECTION("A rejected resize is installed once the way is clear without a new request")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 0.f, 1.7f, 0.f }, ._halfExtents = { 5.f, 0.5f, 5.f } } };
                setup._settings._height = 0.9f;
                setup._changedSettings = setup._settings;
                setup._changedSettings._height = 1.8f;
                setup._changeSettings = true;
                setup._ticks = 10u;
                setup._ticksAfterChange = 5u;
                setup._removeLastBoxAfterChange = true;

                const auto cleared = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(cleared._valid);
                CHECK_FALSE(cleared._shapeChangeRejected);
                CHECK(cleared._rayHitHeight == Catch::Approx(0.95f * 1.8f).margin(0.05f));
            }
            SECTION("A box candidate is fit-checked at the node's yaw, not at the character's previous rotation")
            {
                // The wall's face is 0.38 m from the character: a 0.3 m half width box fits square on, but its corners reach 0.42 m at 45 degrees
                const auto changeToBox = [&](const F32 yawDegrees)
                {
                    CharacterSetup setup{};
                    setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 0.88f, 1.5f, 0.f }, ._halfExtents = { 0.5f, 1.5f, 5.f } } };
                    setup._settings._radius = 0.3f;
                    setup._changedSettings = setup._settings;
                    setup._changedSettings._shape = CharacterShape::BOX;
                    setup._changeSettings = true;
                    setup._sceneNode = true;
                    setup._nodeYawDegrees = yawDegrees;
                    setup._ticks = 10u;
                    setup._ticksAfterChange = 5u;
                    return PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                };
                const auto square = changeToBox(0.f);
                REQUIRE(square._valid);
                CHECK_FALSE(square._shapeChangeRejected);

                const auto yawed = changeToBox(45.f);
                REQUIRE(yawed._valid);
                CHECK(yawed._shapeChangeRejected);
                CHECK(yawed._finalPosition.x == Catch::Approx(0.f).margin(0.02f));
                CHECK(yawed._nodeTeleports == 0u);
            }
            SECTION("A rejected resize survives deactivation while blocked and is installed once the way is clear")
            {
                CharacterSetup setup{};
                // A ledge beside the character's centre line: the short shape clears it, the tall one does not
                setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 0.6f, 1.7f, 0.f }, ._halfExtents = { 0.5f, 0.5f, 5.f } } };
                setup._settings._height = 0.9f;
                setup._changedSettings = setup._settings;
                setup._changedSettings._height = 1.8f;
                setup._changeSettings = true;
                setup._recreateAfterChange = true;
                setup._ticks = 10u;
                setup._ticksAfterChange = 5u;

                const auto blocked = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(blocked._valid);
                CHECK(blocked._shapeChangeRejected);
                CHECK(blocked._rayHitHeight == Catch::Approx(0.95f * 0.9f).margin(0.05f));
                CHECK(blocked._finalPosition.y == Catch::Approx(0.f).margin(0.05f));

                setup._removeLastBoxBeforeRecreate = true;
                const auto cleared = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(cleared._valid);
                CHECK_FALSE(cleared._shapeChangeRejected);
                CHECK(cleared._rayHitHeight == Catch::Approx(0.95f * 1.8f).margin(0.05f));
            }
            SECTION("Recreating a character keeps the velocity the component already holds")
            {
                CharacterSetup setup{};
                setup._start = { 0.f, 10.f, 0.f };
                setup._ticks = 10u;
                setup._recreateAfterChange = true;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._finalVelocity.y < -2.5f);
            }
            SECTION("A character that stops against a wall stops reporting velocity")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 3.f, 1.5f, 0.f }, ._halfExtents = { 0.5f, 1.5f, 5.f } } };
                setup._walkVelocity = { 2.f, 0.f, 0.f };
                setup._ticks = 90u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(std::abs(result._finalVelocity.x) < 0.1f);
            }
            SECTION("A jump that hits the ceiling stops reporting upward velocity")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround(), CharacterBox{ ._center = { 0.f, 2.5f, 0.f }, ._halfExtents = { 5.f, 0.5f, 5.f } } };
                setup._jumpSpeed = 5.f;
                setup._ticks = 3u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._finalVelocity.y < 1.f);
                CHECK(result._maxHeight < 0.3f);
            }
            SECTION("Stair steps and floor snaps are not reported as movement")
            {
                CharacterSetup stairs{};
                stairs._boxes = { CharacterGround(), CharacterBox{ ._center = { 4.f, -0.7f, 0.f }, ._halfExtents = { 3.f, 1.f, 5.f } } };
                stairs._settings._stepHeight = 0.4f;
                stairs._walkVelocity = { 2.f, 0.f, 0.f };
                stairs._ticks = 60u;
                const auto climbed = PhysicsJoltRayTestAccess::probeCharacter(jolt, stairs);
                REQUIRE(climbed._valid);
                CHECK(climbed._finalPosition.y == Catch::Approx(0.3f).margin(0.05f));
                CHECK(climbed._maxPublishedVerticalVelocity < 0.1f);

                const F32 startZ = 17.f;
                CharacterSetup descent{};
                descent._boxes = { CharacterGround(), CharacterRamp(30.f) };
                descent._start = { 0.f, RampHeightAt(30.f, startZ) + 0.05f, startZ };
                descent._walkVelocity = { 0.f, 0.f, -10.f };
                descent._ticks = 30u;
                const auto snapped = PhysicsJoltRayTestAccess::probeCharacter(jolt, descent);
                REQUIRE(snapped._valid);
                CHECK(snapped._ticksUnsupported <= 1u);
                CHECK(std::abs(snapped._finalVelocity.y) < 0.05f);
            }
            SECTION("A platform that starts or stops moving carries the character with its current velocity, parented or not")
            {
                for (const bool parented : { false, true })
                {
                    CAPTURE(parented);
                    CharacterSetup setup{};
                    setup._boxes = { CharacterBox{ ._center = { 0.f, -0.25f, 0.f }, ._halfExtents = { 3.f, 0.25f, 3.f }, ._velocity = { 1.f, 0.f, 0.f } } };
                    setup._sceneNode = parented;
                    setup._parentedToKinematicBox = parented;
                    setup._platformMoveFromTick = 10u;
                    setup._platformMoveUntilTick = 20u;
                    setup._ticks = 30u;
                    const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                    REQUIRE(result._valid);
                    CHECK(result._kinematicBoxEnd.x == Catch::Approx(10.f * 0.033333f).margin(0.001f));
                    CHECK(result._finalPosition.x == Catch::Approx(result._kinematicBoxEnd.x).margin(0.01f));
                    CHECK(result._groundState == CharacterGroundState::ON_GROUND);
                    CHECK(std::abs(result._finalVelocity.x) < 0.05f);
                }
            }
            SECTION("A node whose parent moved while the character stood still is written back")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._sceneNode = true;
                setup._parentShift = { 2.f, 0.f, 0.f };
                setup._parentShiftTick = 20u;
                setup._ticks = 40u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._nodeTeleports == 0u);
                CHECK(result._finalPosition.x == Catch::Approx(0.f).margin(0.01f));
                CHECK(result._nodeWorldPosition.x == Catch::Approx(result._finalPosition.x).margin(0.01f));
                CHECK(result._nodeWorldPosition.z == Catch::Approx(result._finalPosition.z).margin(0.01f));
            }
            SECTION("Characters write back parents before children whatever order they were created in")
            {
                const auto result = PhysicsJoltRayTestAccess::probeCharacterHierarchy(jolt, 30u);
                REQUIRE(result._valid);
                CHECK(result._parentFeet.x > 1.f);
                CHECK(result._childNodeTeleports == 0u);
                CHECK(result._childFeet.x == Catch::Approx(0.f).margin(0.01f));
                CHECK(result._childNodeWorld.x == Catch::Approx(result._childFeet.x).margin(0.01f));
                CHECK(result._childNodeWorld.z == Catch::Approx(result._childFeet.z).margin(0.01f));
            }
            SECTION("A teleport through a scene node survives the next ticks")
            {
                CharacterSetup setup{};
                setup._boxes = { CharacterGround() };
                setup._sceneNode = true;
                setup._ticks = 10u;
                setup._teleport = true;
                setup._teleportTo = { 3.f, 0.5f, -2.f };
                setup._ticksAfterChange = 20u;
                const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._teleported);
                CHECK(result._nodeTeleports == 1u);
                CHECK(result._finalPosition.x == Catch::Approx(3.f).margin(0.01f));
                CHECK(result._finalPosition.z == Catch::Approx(-2.f).margin(0.01f));
                CHECK(result._finalPosition.y == Catch::Approx(0.f).margin(0.05f));
            }
        });
    }

    TEST_CASE( "Play-mode tool drags and impulses move Jolt bodies", "[physics][jolt][physics_tools]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            const auto result = PhysicsJoltRayTestAccess::probePlayToolDrags(jolt);
            REQUIRE(result._valid);
            // 2000 N*s on a 1000 kg box
            CHECK(result._impulseVelocity.x == Catch::Approx(2.f).margin(0.01f));
            CHECK(result._impulseVelocity.y == Catch::Approx(0.f).margin(0.01f));
            // Without gravity compensation the grab point would sag g / w^2 = 1.5 cm
            CHECK(result._springError < 0.01f);
            CHECK(result._springOvershoot < 0.1f);
            CHECK(result._carryError < 0.001f);
            // 0.4 m in one 60 Hz tick is 24 m/s
            CHECK(result._carryReleaseSpeed > 20.f);
            CHECK(result._refusesStatic);
            CHECK(result._refusesKinematic);
            CHECK(result._endsWhenRemoved);
        });
    }

    TEST_CASE( "Play-mode grenade blasts push dynamic bodies away with distance falloff", "[physics][jolt][physics_tools]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            const auto result = PhysicsJoltRayTestAccess::probeRadialImpulse(jolt);
            REQUIRE(result._valid);
            CHECK(result._bodiesPushed == 2u);
            CHECK(result._pushesOutward);
            // 20000 N*s * (1 - 2/8) and * (1 - 6/8) on 1000 kg
            CHECK(result._nearSpeed == Catch::Approx(15.f).margin(0.1f));
            CHECK(result._farSpeed == Catch::Approx(5.f).margin(0.1f));
            CHECK(result._outsideSpeed == 0.f);
            CHECK(result._cappedSpeed == Catch::Approx(1.f).margin(0.01f));
        });
    }

    namespace
    {
        void CheckNear( const float3& actual, const float3& expected, const F32 margin )
        {
            CHECK( actual.x == Catch::Approx( expected.x ).margin( margin ) );
            CHECK( actual.y == Catch::Approx( expected.y ).margin( margin ) );
            CHECK( actual.z == Catch::Approx( expected.z ).margin( margin ) );
        }
    }

    TEST_CASE( "A simulation reset puts a fallen dynamic body back on its node", "[physics][jolt][simulation_reset]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt( directory.path(), false, []( PhysicsJolt& jolt )
        {
            PhysicsJoltRayTestAccess::SimulationResetSetup setup{};
            setup._angularVelocity = float3{ 0.f, 2.f, 1.f };
            const auto result = PhysicsJoltRayTestAccess::ProbeSimulationReset( jolt, setup );
            REQUIRE( result._valid );
            REQUIRE( result._bodyCount == 1u );
            // Exercise the next write-back on the same backend after the probe destroyed its bodies.
            REQUIRE( PhysicsJoltRayTestAccess::ProbeSimulationReset( jolt, setup )._valid );
            const auto& body = result._bodies[0];

            REQUIRE(body._positionAfterFall.y < setup._start.y - 0.5f);
            CHECK(body._linearVelocityAfterFall.y < -1.f);
            REQUIRE(body._angularVelocityAfterFall.y > 1.f);

            CheckNear(body._nodeWorld, setup._start, 1e-5f);
            CheckNear(body._positionAfterReset, body._nodeWorld, 1e-4f);
            CHECK(body._linearVelocityAfterReset == float3{});
            CHECK(body._angularVelocityAfterReset == float3{});
            CHECK(body._activeAfterReset);

            // One more sync without a step leaves both the body and the node where the reset put them
            CheckNear(body._positionAfterSync, body._nodeWorld, 1e-4f);
            CHECK(body._nodeLocalAfterSync == setup._start);
            CHECK(result._writeBackDuringSync == 0u);
            CHECK(result._syncRebased == 0u);
            CHECK(result._syncTeleported == 0u);

            // It falls again from the start pose, as it did the first time
            CHECK(body._positionAfterRun.y < setup._start.y);
            CHECK(body._positionAfterRun.y == Catch::Approx(body._referenceAfterRun.y).margin(1e-3f));
            CHECK(body._positionAfterRun.x == Catch::Approx(setup._start.x).margin(1e-4f));
        });
    }

    TEST_CASE( "A simulation reset does not re-base a dynamic child onto its body", "[physics][jolt][simulation_reset]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt( directory.path(), false, []( PhysicsJolt& jolt )
        {
            PhysicsJoltRayTestAccess::SimulationResetSetup setup{};
            setup._withChild = true;
            const auto result = PhysicsJoltRayTestAccess::ProbeSimulationReset( jolt, setup );
            REQUIRE(result._valid);
            REQUIRE(result._bodyCount == 2u);
            const auto& parent = result._bodies[0];
            const auto& child = result._bodies[1];

            CheckNear(child._nodeWorld, setup._start + setup._childOffset, 1e-5f);
            for (const auto& body : result._bodies)
            {
                REQUIRE(body._positionAfterFall.y < body._nodeWorld.y - 0.5f);
                CheckNear(body._positionAfterReset, body._nodeWorld, 1e-4f);
                CHECK(body._linearVelocityAfterReset == float3{});
                CHECK(body._angularVelocityAfterReset == float3{});
                CHECK(body._activeAfterReset);
                CheckNear(body._positionAfterSync, body._nodeWorld, 1e-4f);
                CHECK(body._positionAfterRun.y == Catch::Approx(body._referenceAfterRun.y).margin(1e-3f));
            }

            CHECK(parent._nodeLocalAfterSync == setup._start);
            CHECK(child._nodeLocalAfterSync == setup._childOffset);
            CHECK(result._writeBackDuringSync == 0u);
            CHECK(result._syncRebased == 0u);
            CHECK(result._syncTeleported == 0u);
            CHECK(child._positionAfterRun.y - parent._positionAfterRun.y == Catch::Approx(setup._childOffset.y).margin(1e-3f));
        });
    }

    TEST_CASE( "Manual colliders form one static body in world space", "[physics][jolt][simulation_reset]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt( directory.path(), false, []( PhysicsJolt& jolt )
        {
            const BoxTestNode box{ jolt.context() };
            box.node().get<TransformComponent>()->setPosition( float3{ 100.f, 0.f, 0.f } );
            box.node().get<TransformComponent>()->setScale( float3{ 2.f } );
            box.body().physicsCollisionGroup( PhysicsGroup::GROUP_DYNAMIC );
            box.body().manualColliders( {
                ManualCollider{ ._centre = { 3.f, 6.f, 5.f }, ._radius = 0.5f, ._halfCylinderHeight = 1.5f },
                ManualCollider{ ._centre = { 3.f, 5.f, 9.f }, ._radius = 0.25f, ._halfCylinderHeight = 0.75f },
            } );
            REQUIRE( jolt.supportsRigidActor( &box.node() ) );
            std::unique_ptr<PhysicsAsset> asset{ jolt.createRigidActor( &box.node(), box.body() ) };
            REQUIRE( asset != nullptr );
            CHECK( jolt.bodyCounts()._bodies == 1u );

            PhysicsRayQueryScratch scratch;
            vector<SGNRayResult> hits;
            const auto distanceAlongX = [&jolt, &scratch, &hits]( const F32 y, const F32 z )
            {
                Ray ray{};
                ray._origin    = float4{ 0.f, y, z, 1.f };
                ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
                REQUIRE( jolt.intersect( ray, { 0.f, 200.f }, hits, scratch ) == PhysicsQueryStatus::EXECUTED );
                return hits.empty() ? -1.f : hits.front().dist;
            };
            const auto checkShapes = [&distanceAlongX]()
            {
                CHECK( distanceAlongX( 5.f, 5.f ) == Catch::Approx( 2.5f ) );
                CHECK( distanceAlongX( 5.f, 7.f ) == -1.f );
                CHECK( distanceAlongX( 5.f, 9.f ) == Catch::Approx( 2.75f ) );
                CHECK( distanceAlongX( 7.f, 9.f ) == -1.f );
                CHECK( distanceAlongX( 0.f, 0.f ) == -1.f );
            };
            checkShapes();

            asset->syncFromSceneNode();
            asset->resetSimulationState();
            asset->sceneActive( false );
            asset->sceneActive( true );
            checkShapes();

            box.body().physicsCollisionGroup( PhysicsGroup::GROUP_DYNAMIC );
            CHECK( box.body().physicsCollisionGroup() == PhysicsGroup::GROUP_STATIC );
            asset->physicsCollisionGroup( PhysicsGroup::GROUP_DYNAMIC );
            CHECK( asset->dynamicBodyHandle() == U32_MAX );

            asset.reset();
            box.body().manualColliders( {} );
            asset.reset( jolt.createRigidActor( &box.node(), box.body() ) );
            REQUIRE( asset != nullptr );
            CHECK( distanceAlongX( 5.f, 5.f ) == -1.f );
            CHECK( distanceAlongX( 0.f, 0.f ) == Catch::Approx( 99.f ) );
        } );
    }

    TEST_CASE( "Trunk colliders follow the water that is moved over their trees", "[physics][jolt][vegetation][water]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt( directory.path(), false, []( PhysicsJolt& jolt )
        {
            const auto trunkAt = []( const float3& base )
            {
                VegetationData tree{};
                tree._positionAndScale = float4{ base, 1.f };
                return BuildTrunkCollider( tree, { 0.5f, 10.f } ).value();
            };
            const std::array trunks{ trunkAt( { 3.f, -1.f, 0.f } ),    // In the lake
                                     trunkAt( { 3.f, 1.f, 3.f } ),     // Above its surface
                                     trunkAt( { 3.f, -1.f, 20.f } ),   // Beside it
                                     trunkAt( { 3.f, -1.f, 100.f } ) };// In water without a size
            std::array<WaterBodyData, 2u> water{};
            water[0]._positionW = { 3.f, 0.f, 100.f, 0.f };
            water[1]._positionW = { 3.f, 0.f, 0.f, 0.f };
            water[1]._extents   = { 10.f, 4.f, 10.f, 0.f };

            const BoxTestNode chunk{ jolt.context() };
            std::unique_ptr<PhysicsAsset> asset;
            PhysicsRayQueryScratch scratch;
            vector<SGNRayResult> hits;
            const auto solidTrunks = [&jolt, &trunks, &chunk, &asset, &scratch, &hits]()
            {
                asset.reset();
                asset.reset( jolt.createRigidActor( &chunk.node(), chunk.body() ) );
                REQUIRE( asset != nullptr );
                std::array<bool, 4u> solid{};
                for ( size_t i = 0u; i < trunks.size(); ++i )
                {
                    Ray ray{};
                    ray._origin    = float4{ -5.f, 5.f, trunks[i]._centre.z, 1.f };
                    ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
                    REQUIRE( jolt.intersect( ray, { 0.f, 20.f }, hits, scratch ) == PhysicsQueryStatus::EXECUTED );
                    solid[i] = !hits.empty();
                }
                return solid;
            };

            UpdateTrunkColliders( chunk.body(), trunks, water );
            CHECK( solidTrunks() == std::array{ false, true, true, true } );

            const ManualCollider* colliders = chunk.body().manualColliders().data();
            water[1]._positionW.x = 4.f;
            UpdateTrunkColliders( chunk.body(), trunks, water );
            CHECK( chunk.body().manualColliders().data() == colliders );

            water[1]._positionW.z = 20.f;
            UpdateTrunkColliders( chunk.body(), trunks, water );
            CHECK( solidTrunks() == std::array{ true, true, false, true } );

            water[1] = {};
            UpdateTrunkColliders( chunk.body(), trunks, water );
            CHECK( solidTrunks() == std::array{ true, true, true, true } );
        } );
    }

    TEST_CASE( "A simulation reset puts a character back on its node with no velocity or ground state", "[physics][jolt][character][simulation_reset]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt( directory.path(), false, []( PhysicsJolt& jolt )
        {
            CharacterSetup setup{};
            setup._boxes = { CharacterGround() };
            setup._sceneNode = true;
            setup._resetToStart = true;
            setup._walkVelocity = { 2.f, 0.f, 0.f };
            setup._ticks = 30u;
            const auto result = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
            REQUIRE(result._valid);

            REQUIRE(result._positionBeforeReset.x > 1.f);
            CHECK(result._velocityBeforeReset.x == Catch::Approx(2.f).margin(0.05f));
            CHECK(result._groundStateBeforeReset == CharacterGroundState::ON_GROUND);

            CheckNear(result._positionAfterReset, setup._start, 1e-4f);
            CHECK(result._velocityAfterReset == float3{});
            CHECK(result._groundStateAfterReset == CharacterGroundState::IN_AIR);
            CHECK(result._groundNormalAfterReset == float3{});
            CHECK(result._groundVelocityAfterReset == float3{});
            CHECK(result._submergedFractionAfterReset == 0.f);

            CHECK(result._teleportsAfterReset == 0u);
            CHECK_FALSE(result._writeBackMovedNodeAfterReset);
            CheckNear(result._nodeAfterReset, setup._start, 1e-4f);
        });
    }
} //namespace Divide
