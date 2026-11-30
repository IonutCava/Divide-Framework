// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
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
        constexpr F32 subStepSec = 1.f / to_F32( PHYSICS_COLLISION_STEPS_PER_SECOND );

        for ( const F32 speed : { 0.25f, 1.f, 2.f, 10.f } )
        {
            const F32 stepSec = SimulatedTickSeconds( FIXED_UPDATE_RATE_US, speed );
            const I32 steps = CollisionStepsFor( stepSec );
            CHECK( stepSec / to_F32( steps ) <= subStepSec * 1.0001f );
            CHECK( ( steps == 1 || stepSec / to_F32( steps - 1 ) > subStepSec ) );
        }

        CHECK( CollisionStepsFor( 0.f ) == 1 );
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

    TEST_CASE( "Physics capacities default to the existing values and reject invalid requests", "[physics][configuration]" )
    {
        const Configuration config{};
        CHECK( config.physics.maxBodies == 1024u );
        CHECK( config.physics.maxBodyPairs == 1024u );
        CHECK( config.physics.maxContactConstraints == 1024u );

        CHECK( Configuration::Physics::resolveCapacity( 4096u ) == 4096u );
        CHECK( Configuration::Physics::resolveCapacity( Configuration::Physics::MAX_CAPACITY ) == Configuration::Physics::MAX_CAPACITY );
        CHECK( Configuration::Physics::resolveCapacity( 0u ) == Configuration::Physics::DEFAULT_CAPACITY );
        CHECK( Configuration::Physics::resolveCapacity( Configuration::Physics::MAX_CAPACITY + 1u ) == Configuration::Physics::DEFAULT_CAPACITY );
        CHECK( Configuration::Physics::resolveCapacity( U32_MAX ) == Configuration::Physics::DEFAULT_CAPACITY );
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
            CHECK( loaded.physics.maxBodies == Configuration::Physics::DEFAULT_CAPACITY );
            CHECK( loaded.physics.maxBodyPairs == Configuration::Physics::DEFAULT_CAPACITY );
            CHECK( loaded.physics.maxContactConstraints == Configuration::Physics::DEFAULT_CAPACITY );
        }

        SECTION( "malformed values are reported and keep the defaults" )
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
            CHECK( loaded.physics.maxBodies == Configuration::Physics::DEFAULT_CAPACITY );
            CHECK( loaded.physics.maxBodyPairs == Configuration::Physics::DEFAULT_CAPACITY );
            CHECK( loaded.physics.maxContactConstraints == Configuration::Physics::DEFAULT_CAPACITY );
        }

        SECTION( "invalid programmatic values are normalized on save" )
        {
            {
                std::ofstream output{ directory / fileName };
                output << "<config><physics/></config>";
                REQUIRE( output.good() );
            }
            Configuration invalid{};
            REQUIRE( XML::loadFromXML( invalid, path, fileName ) );
            invalid.physics.maxBodies = 0u;
            invalid.physics.maxBodyPairs = Configuration::Physics::MAX_CAPACITY + 1u;
            REQUIRE( XML::saveToXML( invalid, path, fileName ) );

            boost::property_tree::ptree tree;
            XML::readXML( path / fileName, tree );
            CHECK( tree.get<U32>( "config.physics.maxBodies" ) == Configuration::Physics::DEFAULT_CAPACITY );
            CHECK( tree.get<U32>( "config.physics.maxBodyPairs" ) == Configuration::Physics::DEFAULT_CAPACITY );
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

        SECTION( "invalid values fall back to the defaults" )
        {
            context.config().physics.maxBodies = 0u;
            context.config().physics.maxBodyPairs = Configuration::Physics::MAX_CAPACITY + 1u;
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
            CHECK( counts._bodyCap == Configuration::Physics::DEFAULT_CAPACITY );
            CHECK( counts._pairCap == Configuration::Physics::DEFAULT_CAPACITY );
            CHECK( counts._contactCap == 300u );
        }
    }
} //namespace Divide
