// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"
#include "Physics/None/Headers/None.h"
#include "Graphs/Headers/SceneNodeFwd.h"
#include "Core/Math/Headers/Ray.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
#include "Utility/Headers/XMLParser.h"

#include <algorithm>
#include <limits>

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
        boost::property_tree::ptree tree;
        tree.put( "options.visibility", 100.f );
        CHECK( LoadPhysicsSceneSettings( tree ) == PhysicsSceneSettings{} );

        tree.put( "physics.velocitySteps", 20 );
        const PhysicsSceneSettings partial = LoadPhysicsSceneSettings( tree );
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

        boost::property_tree::ptree tree;
        SavePhysicsSceneSettings( tree, settings );
        CHECK( LoadPhysicsSceneSettings( tree ) == settings );
    }

    TEST_CASE( "Scene physics settings are sanitized before saving", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        PhysicsSceneSettings invalid;
        invalid._gravity.x = std::numeric_limits<F32>::quiet_NaN();
        invalid._collisionStepsPerSecond = 0u;
        invalid._velocitySteps = Config::Physics::MAX_VELOCITY_STEPS + 1u;
        invalid._positionSteps = 0u;

        boost::property_tree::ptree tree;
        SavePhysicsSceneSettings( tree, invalid );
        const PhysicsSceneSettings saved = LoadPhysicsSceneSettings( tree );
        CHECK( saved._gravity == DEFAULT_GRAVITY );
        CHECK( saved._collisionStepsPerSecond == Config::Physics::MIN_COLLISION_STEPS_PER_SECOND );
        CHECK( saved._velocitySteps == Config::Physics::MAX_VELOCITY_STEPS );
        CHECK( saved._positionSteps == Config::Physics::MIN_POSITION_STEPS );
    }

    TEST_CASE( "Scene physics settings clamp counts and reject malformed values without wrapping", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        boost::property_tree::ptree tree;
        tree.put( "physics.collisionStepsPerSecond", -5 );
        tree.put( "physics.velocitySteps", "999999999999999999999" );
        tree.put( "physics.positionSteps", "abc" );
        PhysicsSceneSettings loaded = LoadPhysicsSceneSettings( tree );
        CHECK( loaded._collisionStepsPerSecond == Config::Physics::MIN_COLLISION_STEPS_PER_SECOND );
        CHECK( loaded._velocitySteps == Config::Physics::MAX_VELOCITY_STEPS );
        CHECK( loaded._positionSteps == Config::Physics::DEFAULT_POSITION_STEPS );

        tree.put( "physics.collisionStepsPerSecond", 100000 );
        tree.put( "physics.velocitySteps", -1 );
        tree.put( "physics.positionSteps", 0 );
        loaded = LoadPhysicsSceneSettings( tree );
        CHECK( loaded._collisionStepsPerSecond == Config::Physics::MAX_COLLISION_STEPS_PER_SECOND );
        CHECK( loaded._velocitySteps == Config::Physics::MIN_VELOCITY_STEPS );
        CHECK( loaded._positionSteps == Config::Physics::MIN_POSITION_STEPS );

        tree.put( "physics.collisionStepsPerSecond", "1.5" );
        CHECK( LoadPhysicsSceneSettings( tree )._collisionStepsPerSecond == Config::Physics::DEFAULT_COLLISION_STEPS_PER_SECOND );
    }

    TEST_CASE( "Scene physics gravity resets to the default when malformed or non-finite", "[physics][scene-settings]" )
    {
        platformInitRunListener::PlatformInit();
        boost::property_tree::ptree tree;
        tree.put( "physics.gravity.<xmlattr>.y", -2.f );
        CHECK( LoadPhysicsSceneSettings( tree )._gravity == float3{ DEFAULT_GRAVITY.x, -2.f, DEFAULT_GRAVITY.z } );

        tree.put( "physics.gravity.<xmlattr>.x", "nan" );
        CHECK( LoadPhysicsSceneSettings( tree )._gravity == DEFAULT_GRAVITY );

        tree.put( "physics.gravity.<xmlattr>.x", "0" );
        tree.put( "physics.gravity.<xmlattr>.z", "inf" );
        CHECK( LoadPhysicsSceneSettings( tree )._gravity == DEFAULT_GRAVITY );

        tree.put( "physics.gravity.<xmlattr>.z", "oops" );
        CHECK( LoadPhysicsSceneSettings( tree )._gravity == DEFAULT_GRAVITY );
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
        const std::filesystem::path directory = std::filesystem::temp_directory_path() /
                                                ( "divide-physics-config-" + std::to_string( suffix ) );
        REQUIRE( std::filesystem::create_directory( directory ) );
        constexpr const char* fileName = "config.xml";
        SCOPE_EXIT
        {
            std::error_code error;
            std::filesystem::remove_all( directory, error );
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

            boost::property_tree::ptree tree;
            XML::readXML( path / fileName, tree );
            CHECK( tree.get<U32>( "config.physics.maxBodies" ) == 0u );
            CHECK( tree.get<U32>( "config.physics.maxBodyPairs" ) == Config::Physics::MAX_CAPACITY + 1u );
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
} //namespace Divide
