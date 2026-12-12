// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"
#include "Physics/None/Headers/None.h"
#include "Scenes/Headers/PhysicsPlayTools.h"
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

    TEST_CASE( "Physics capacities default to 4096", "[physics][configuration]" )
    {
        const Configuration config{};
        CHECK( config.physics.maxBodies == 4096u );
        CHECK( config.physics.maxBodyPairs == 4096u );
        CHECK( config.physics.maxContactConstraints == 4096u );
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
            CHECK( counts._bodyCap == 4096u );
            CHECK( counts._pairCap == 4096u );
            CHECK( counts._contactCap == 4096u );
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
        // an effect test in the [character] cases, and a row in the physics.md tuning table, then add it here.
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
                    setup._water = true;
                    setup._waterMin = { -5.f, 0.f, -5.f };
                    setup._waterMax = { 5.f, 3.f, 5.f };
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
                setup._water = true;
                setup._waterMin = { -5.f, -1.f, -5.f };
                setup._waterMax = { 5.f, 0.9f, 5.f };
                setup._ticks = 10u;
                const auto wading = PhysicsJoltRayTestAccess::probeCharacter(jolt, setup);
                REQUIRE(wading._valid);
                CHECK(wading._submergedFraction == Catch::Approx(0.5f).margin(0.02f));

                setup._waterMax.y = 5.f;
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

    TEST_CASE( "Play-mode physics tool input rules", "[physics][physics_tools]" )
    {
        using State = PhysicsPlayTools::PlayerState;
        using Shape = PhysicsPlayTools::SpawnShape;

        SECTION("Nothing happens while the tools are off")
        {
            State state{};
            state.pressGrab(int2(1, 2));
            state.poke(int2(1, 2));
            state.wheel(3);
            state.toggleMode();
            state.requestSpawn(Shape::BOX);
            CHECK_FALSE(state._grabRequested);
            CHECK_FALSE(state._pokeRequested);
            CHECK(state._pendingWheel == 0);
            CHECK(state._mode == PhysicsDragMode::SPRING);
            CHECK(state._pendingSpawn == Shape::COUNT);
            CHECK_FALSE(state.ownsMouse());
        }
        SECTION("The toggle turns the tools on and off")
        {
            State state{};
            state.toggleEnabled();
            CHECK(state.ownsMouse());
            state.toggleEnabled();
            CHECK_FALSE(state.ownsMouse());
        }
        SECTION("Enabled tools take the mouse and keys")
        {
            State state{};
            state.enable(true);
            CHECK(state.ownsMouse());
            state.pressGrab(int2(3, 4));
            CHECK(state._grabRequested);
            CHECK(state._cursor == int2(3, 4));
            state.poke(int2(5, 6));
            CHECK(state._pokeRequested);
            state.toggleMode();
            CHECK(state._mode == PhysicsDragMode::CARRY);
            state.toggleMode();
            CHECK(state._mode == PhysicsDragMode::SPRING);
            state.requestSpawn(Shape::GRENADE);
            CHECK(state._pendingSpawn == Shape::GRENADE);
        }
        SECTION("The wheel steps the impulse when idle and the hold distance while grabbing")
        {
            State state{};
            state.enable(true);
            state.wheel(2);
            state.consumeWheel();
            CHECK(state._impulse == Catch::Approx(Config::Physics::PLAY_TOOL_DEFAULT_IMPULSE * 1.25f * 1.25f));
            CHECK(state._pendingWheel == 0);

            const F32 impulse = state._impulse;
            state._grabbedNode = 7;
            state._holdDistance = 10.f;
            state.wheel(-1);
            state.consumeWheel();
            CHECK(state._holdDistance == Catch::Approx(10.f / 1.1f));
            CHECK(state._impulse == impulse);
        }
        SECTION("Wheel steps are clamped to their ranges")
        {
            CHECK(PhysicsPlayTools::StepImpulse(50.f, 1000) == Config::Physics::PLAY_TOOL_MAX_IMPULSE);
            CHECK(PhysicsPlayTools::StepImpulse(50.f, -1000) == Config::Physics::PLAY_TOOL_MIN_IMPULSE);
            CHECK(PhysicsPlayTools::StepHoldDistance(1.f, 1000) == Config::Physics::PLAY_TOOL_MAX_HOLD_DISTANCE);
            CHECK(PhysicsPlayTools::StepHoldDistance(1.f, -1000) == Config::Physics::PLAY_TOOL_MIN_HOLD_DISTANCE);
        }
        SECTION("Turning the tools off ends the grab and drops pending requests")
        {
            State state{};
            state.enable(true);
            state._grabbedNode = 5;
            state._grabbingCharacter = true;
            state.poke(int2(0, 0));
            state.requestSpawn(Shape::BOX);
            state.wheel(1);
            state.toggleEnabled();
            CHECK_FALSE(state.grabbing());
            CHECK_FALSE(state._grabbingCharacter);
            CHECK_FALSE(state._pokeRequested);
            CHECK(state._pendingSpawn == Shape::COUNT);
            CHECK(state._pendingWheel == 0);
            CHECK_FALSE(state.ownsMouse());
        }
        SECTION("Releasing the button ends a grab or cancels one not attempted yet")
        {
            State state{};
            state.enable(true);
            state.pressGrab(int2(0, 0));
            state.releaseGrab();
            CHECK_FALSE(state._grabRequested);
            state._grabbedNode = 9;
            state.releaseGrab();
            CHECK_FALSE(state.grabbing());
            CHECK(state.ownsMouse());
        }
    }

    TEST_CASE( "Character drags reach and hold their target", "[physics][physics_tools][character]" )
    {
        constexpr F32 dt = 1.f / 60.f;
        const float3 gravityStep{ 0.f, -9.81f * dt, 0.f };

        SECTION("Carry reaches the target in one controller tick")
        {
            const float3 error{ 0.3f, 0.2f, -0.1f };
            const float3 velocity = PhysicsPlayTools::CharacterDragVelocity(float3{ 1.f, -2.f, 0.f }, error, gravityStep, PhysicsDragMode::CARRY, dt);
            // The controller adds this tick's gravity before it moves
            const float3 moved = (velocity + gravityStep) * dt;
            CHECK(moved.x == Catch::Approx(error.x).margin(1e-4f));
            CHECK(moved.y == Catch::Approx(error.y).margin(1e-4f));
            CHECK(moved.z == Catch::Approx(error.z).margin(1e-4f));
        }
        SECTION("Carry speed is clamped")
        {
            const float3 velocity = PhysicsPlayTools::CharacterDragVelocity(VECTOR3_ZERO, float3{ 100.f, 0.f, 0.f }, gravityStep, PhysicsDragMode::CARRY, dt);
            CHECK(velocity.length() <= Config::Physics::PLAY_TOOL_MAX_CARRY_SPEED + 1e-3f);
        }
        SECTION("A spring drag settles on the target without overshooting")
        {
            const float3 target{ 2.f, 1.f, 0.f };
            float3 position = VECTOR3_ZERO;
            float3 velocity = VECTOR3_ZERO;
            F32 overshoot = 0.f;
            for (U32 tick = 0u; tick < 180u; ++tick)
            {
                velocity = PhysicsPlayTools::CharacterDragVelocity(velocity, target - position, gravityStep, PhysicsDragMode::SPRING, dt);
                velocity += gravityStep;
                position += velocity * dt;
                overshoot = std::max(overshoot, position.x - target.x);
            }
            CHECK(position.distance(target) < 0.005f);
            CHECK(overshoot < 0.1f);
        }
        SECTION("A zero tick leaves the velocity unchanged")
        {
            const float3 velocity{ 1.f, 2.f, 3.f };
            CHECK(PhysicsPlayTools::CharacterDragVelocity(velocity, float3{ 5.f, 0.f, 0.f }, VECTOR3_ZERO, PhysicsDragMode::SPRING, 0.f) == velocity);
        }
    }

    namespace
    {
        void CheckNear(const float3& actual, const float3& expected, const F32 margin)
        {
            CHECK(actual.x == Catch::Approx(expected.x).margin(margin));
            CHECK(actual.y == Catch::Approx(expected.y).margin(margin));
            CHECK(actual.z == Catch::Approx(expected.z).margin(margin));
        }
    }

    TEST_CASE( "A simulation reset puts a fallen dynamic body back on its node", "[physics][jolt][simulation_reset]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            PhysicsJoltRayTestAccess::SimulationResetSetup setup{};
            const auto result = PhysicsJoltRayTestAccess::probeSimulationReset(jolt, setup);
            REQUIRE(result._valid);
            REQUIRE(result._bodyCount == 1u);
            const auto& body = result._bodies[0];

            REQUIRE(body._positionAfterFall.y < setup._start.y - 0.5f);
            CHECK(body._linearVelocityAfterFall.y < -1.f);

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
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
        {
            PhysicsJoltRayTestAccess::SimulationResetSetup setup{};
            setup._withChild = true;
            const auto result = PhysicsJoltRayTestAccess::probeSimulationReset(jolt, setup);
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

    TEST_CASE( "A simulation reset puts a character back on its node with no velocity or ground state", "[physics][jolt][character][simulation_reset]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ScopedCacheDirectory directory;
        WithJolt(directory.path(), false, [&](PhysicsJolt& jolt)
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
