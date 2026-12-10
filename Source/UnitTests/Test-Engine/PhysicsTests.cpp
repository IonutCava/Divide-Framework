// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"
#include "Physics/None/Headers/None.h"
#include "Graphs/Headers/SceneNodeFwd.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/Ray.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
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
            PhysicsQueryStatus intersect(const Ray&, float2, vector<SGNRayResult>&, PhysicsRayQueryScratch&) const override { return PhysicsQueryStatus::UNAVAILABLE; }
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
            hits.push_back({ 42, 1.f, false, "stale" });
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
            hits.push_back({ 42, 1.f, false, "stale" });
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
        hits.push_back({ 42, 1.f, false, "stale" });
        CHECK(none.intersect(ray, float2{0.f, 10.f}, hits, scratch) == PhysicsQueryStatus::UNAVAILABLE);
        CHECK(hits.empty());

        PhysicsJolt jolt{ context };
        hits.push_back({ 42, 1.f, false, "stale" });
        CHECK(jolt.intersect(ray, float2{0.f, 10.f}, hits, scratch) == PhysicsQueryStatus::UNAVAILABLE);
        CHECK(hits.empty());
        REQUIRE(jolt.initPhysicsAPI(1.f) == ErrorCode::NO_ERR);
        SCOPE_EXIT { CHECK(jolt.closePhysicsAPI()); };
        hits.push_back({ 42, 1.f, false, "stale" });
        CHECK(jolt.intersect(ray, float2{0.f, 10.f}, hits, scratch) == PhysicsQueryStatus::EXECUTED);
        CHECK(hits.empty());
        hits.push_back({ 42, 1.f, false, "stale" });
        CHECK(jolt.intersect(ray, float2{10.f, 0.f}, hits, scratch) == PhysicsQueryStatus::EXECUTED);
        CHECK(hits.empty());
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

    TEST_CASE( "Pose position tolerance grows with distance from the origin", "[physics]" )
    {
        CHECK( PositionTolerance( float3{ 0.f, 0.f, 0.f } ) == Catch::Approx( 1e-3f ) );
        CHECK( PositionTolerance( float3{ 10.f, 5.f, -3.f } ) == Catch::Approx( 1e-3f ) );

        // max(1 mm, distance * 2e-6): pins both the floor and the relative scale so a looser
        // relativeTolerance cannot slip through a lower-bound-only check
        CHECK( PositionTolerance( float3{ 3000.f, 0.f, 0.f } ) == Catch::Approx( 3000.f * 2e-6f ) );
        CHECK( PositionTolerance( float3{ 0.f, 0.f, -10000.f } ) == Catch::Approx( 10000.f * 2e-6f ) );
        CHECK( PositionTolerance( float3{ 3000.f, 0.f, 0.f } ) < 1e-2f );
        CHECK( PositionTolerance( float3{ 0.f, 0.f, -10000.f } ) < 5e-2f );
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

    TEST_CASE( "Physics capacities default to the existing values", "[physics][configuration]" )
    {
        const Configuration config{};
        CHECK( config.physics.maxBodies == 1024u );
        CHECK( config.physics.maxBodyPairs == 1024u );
        CHECK( config.physics.maxContactConstraints == 1024u );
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

        SECTION( "defaults are retained" )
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
            CHECK( counts._bodyCap == 1024u );
            CHECK( counts._pairCap == 1024u );
            CHECK( counts._contactCap == 1024u );
            CHECK( counts._bodies == 0u );
        }

        SECTION( "configured values reach the world" )
        {
            context.config().physics.maxBodies = 2048u;
            context.config().physics.maxBodyPairs = 4096u;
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
            CHECK( counts._pairCap == 4096u );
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

    TEST_CASE( "A body slides off the quad ramp and settles on terrain", "[physics][jolt][terrain]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            const auto result = PhysicsJoltRayTestAccess::dropSphereFromRamp(jolt);
            REQUIRE(result._rampContactTick > 0u);
            REQUIRE(result._rampExitTick > result._rampContactTick);
            REQUIRE(result._terrainContactTick > result._rampExitTick);
            CHECK(result._restingHeight == Catch::Approx(0.5f).margin(0.03f));
            CHECK(result._restingSpeed < 0.03f);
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
        JoltWaterVolumes volumes;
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
            using Setup = PhysicsJoltRayTestAccess::WaterProbeSetup;

            SECTION("A body lighter than the fluid rises and settles at its floating depth")
            {
                Setup setup{};
                setup._fluid._linearDrag = Config::Physics::MAX_FLUID_DRAG;
                setup._ticks = 1200u;
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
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
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
                REQUIRE(result._valid);
                REQUIRE(result._asleepBeforeRaise);
                CHECK(result._finalPosition.y == Catch::Approx(1.5f - 1.f / 1.1f).margin(0.05f));
            }
            SECTION("A body heavier than the fluid sinks, slower than in free fall")
            {
                Setup setup{};
                setup._fluid._buoyancy = 0.5f;
                setup._ticks = 60u;
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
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
                const auto free = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
                setup._fluid._linearDrag = 2.f;
                const auto dragged = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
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
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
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
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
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
                const auto flat = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
                REQUIRE(flat._valid);
                CHECK(flat._activeVolumes == 0u);
                CHECK(flat._buoyantImpulses == 0u);
                setup._volumeMax = { 5.f, std::numeric_limits<F32>::quiet_NaN(), 5.f };
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._activeVolumes == 0u);
                CHECK(result._buoyantImpulses == 0u);
            }
            SECTION("A body outside the box is unaffected")
            {
                Setup setup{};
                setup._bodyStart = { 20.f, -2.f, 0.f };
                setup._ticks = 60u;
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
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
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._buoyantImpulses == 0u);
                CHECK(result._finalVelocity == float3{ 1.f, 0.f, 0.f });
            }
            SECTION("A zero-length tick applies nothing")
            {
                Setup setup{};
                setup._tickUS = 0u;
                setup._ticks = 10u;
                const auto result = PhysicsJoltRayTestAccess::probeWaterVolume(jolt, setup);
                REQUIRE(result._valid);
                CHECK(result._buoyantImpulses == 0u);
                CHECK(result._finalPosition == setup._bodyStart);
            }
        });
    }
} //namespace Divide
