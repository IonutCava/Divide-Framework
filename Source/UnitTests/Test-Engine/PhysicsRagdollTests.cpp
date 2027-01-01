// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "AllocationTrackerTestAccess.h"
#include "JoltTestWorld.h"

#include "Core/Headers/Configuration.h"
#include "Core/Math/Headers/Ray.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Physics/Headers/PhysicsRagdoll.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"

namespace Divide
{
    namespace
    {
        /// A human figure 1.78 m tall, facing -Z with its arms hanging. The pelvis and the head start at their centres,
        /// feet at the ankle, and every other part at its upper end.
        enum class Bone : U8
        {
            PELVIS = 0,
            WAIST,
            CHEST,
            HEAD,
            LEFT_UPPER_ARM,
            LEFT_FOREARM,
            RIGHT_UPPER_ARM,
            RIGHT_FOREARM,
            LEFT_THIGH,
            LEFT_SHIN,
            LEFT_FOOT,
            RIGHT_THIGH,
            RIGHT_SHIN,
            RIGHT_FOOT,
            COUNT
        };

        constexpr size_t BONE_COUNT              = to_base( Bone::COUNT );
        constexpr F32 STANDING_HIP_HEIGHT        = 0.98f;
        constexpr U32 SIMULATED_TICKS_PER_SECOND = 60u;
        // Jolt's results differ a little between compilers and processors, so every limit here leaves room above what was
        // measured, yet stays below what a part that passed through, or a joint that came apart, would show.
        constexpr U32 MAX_SETTLE_TICKS           = 10u * SIMULATED_TICKS_PER_SECOND;
        /// Less than the thickness of the thinnest limb
        constexpr F32 FLOOR_TOLERANCE            = 0.05f;
        constexpr F32 MOVING_JOINT_TOLERANCE     = 0.15f;
        constexpr F32 RESTING_JOINT_TOLERANCE    = 0.05f;

        using Parts = std::array<PhysicsRagdollPart, BONE_COUNT>;
        using Pose  = std::array<PhysicsRagdollPose, BONE_COUNT>;
        /// Forward bend of each part relative to its parent, in degrees
        using Bends = std::array<F32, BONE_COUNT>;

        [[nodiscard]] quatf BendForward( const F32 degrees )
        {
            return quatf( WORLD_X_AXIS, Angle::to_RADIANS( Angle::DEGREES_F( degrees ) ) );
        }

        [[nodiscard]] Parts HumanParts()
        {
            Parts parts{};
            const auto at = [&parts]( const Bone bone ) -> PhysicsRagdollPart& { return parts[to_base( bone )]; };

            at( Bone::PELVIS ) = { ._halfExtents = { 0.16f, 0.09f, 0.11f }, ._mass = 11.f, ._shape = PhysicsRagdollShape::BOX };

            at( Bone::WAIST ) = { ._halfExtents     = { 0.14f, 0.11f, 0.1f },
                                  ._shapeOffset     = { 0.f, -0.11f, 0.f },
                                  ._joint           = { 0.f, -0.22f, 0.f },
                                  ._mass            = 9.f,
                                  ._swingXDegrees   = 30.f,
                                  ._swingZDegrees   = 20.f,
                                  ._twistMinDegrees = -20.f,
                                  ._twistMaxDegrees = 20.f,
                                  ._parent          = to_base( Bone::PELVIS ),
                                  ._shape           = PhysicsRagdollShape::BOX };

            at( Bone::CHEST ) = { ._halfExtents     = { 0.17f, 0.15f, 0.11f },
                                  ._shapeOffset     = { 0.f, -0.15f, 0.f },
                                  ._joint           = { 0.f, -0.3f, 0.f },
                                  ._mass            = 16.f,
                                  ._swingXDegrees   = 30.f,
                                  ._swingZDegrees   = 20.f,
                                  ._twistMinDegrees = -25.f,
                                  ._twistMaxDegrees = 25.f,
                                  ._parent          = to_base( Bone::WAIST ),
                                  ._shape           = PhysicsRagdollShape::BOX };

            at( Bone::HEAD ) = { ._halfExtents     = { 0.1f, 0.13f, 0.1f },
                                 ._joint           = { 0.f, -0.17f, 0.f },
                                 ._mass            = 5.f,
                                 ._swingXDegrees   = 40.f,
                                 ._swingZDegrees   = 30.f,
                                 ._twistMinDegrees = -60.f,
                                 ._twistMaxDegrees = 60.f,
                                 ._parent          = to_base( Bone::CHEST ) };

            for ( const F32 side : { -1.f, 1.f } )
            {
                const bool isLeft = side < 0.f;

                const Bone upperArm = isLeft ? Bone::LEFT_UPPER_ARM : Bone::RIGHT_UPPER_ARM;
                at( upperArm ) = { ._halfExtents     = { 0.05f, 0.155f, 0.05f },
                                   ._shapeOffset     = { 0.f, -0.155f, 0.f },
                                   ._jointInParent   = { side * 0.19f, -0.07f, 0.f },
                                   ._mass            = 2.2f,
                                   ._swingXDegrees   = 90.f,
                                   ._swingZDegrees   = 80.f,
                                   ._twistMinDegrees = -45.f,
                                   ._twistMaxDegrees = 45.f,
                                   ._parent          = to_base( Bone::CHEST ) };

                // Elbows bend forward from 0 to 140 degrees, knees backward by as much
                at( isLeft ? Bone::LEFT_FOREARM : Bone::RIGHT_FOREARM ) = { ._restRotation    = BendForward( 70.f ),
                                                                            ._halfExtents     = { 0.04f, 0.175f, 0.04f },
                                                                            ._shapeOffset     = { 0.f, -0.175f, 0.f },
                                                                            ._jointInParent   = { 0.f, -0.31f, 0.f },
                                                                            ._mass            = 1.9f,
                                                                            ._swingXDegrees   = 70.f,
                                                                            ._swingZDegrees   = 5.f,
                                                                            ._twistMinDegrees = -60.f,
                                                                            ._twistMaxDegrees = 60.f,
                                                                            ._parent          = to_base( upperArm ) };

                const Bone thigh = isLeft ? Bone::LEFT_THIGH : Bone::RIGHT_THIGH;
                at( thigh ) = { ._restRotation    = BendForward( 40.f ),
                                ._halfExtents     = { 0.07f, 0.215f, 0.07f },
                                ._shapeOffset     = { 0.f, -0.215f, 0.f },
                                ._jointInParent   = { side * 0.1f, -0.03f, 0.f },
                                ._mass            = 8.5f,
                                ._swingXDegrees   = 70.f,
                                ._swingZDegrees   = 35.f,
                                ._twistMinDegrees = -25.f,
                                ._twistMaxDegrees = 25.f,
                                ._parent          = to_base( Bone::PELVIS ) };

                const Bone shin = isLeft ? Bone::LEFT_SHIN : Bone::RIGHT_SHIN;
                at( shin ) = { ._restRotation    = BendForward( -70.f ),
                               ._halfExtents     = { 0.05f, 0.215f, 0.05f },
                               ._shapeOffset     = { 0.f, -0.215f, 0.f },
                               ._jointInParent   = { 0.f, -0.43f, 0.f },
                               ._mass            = 3.5f,
                               ._swingXDegrees   = 70.f,
                               ._swingZDegrees   = 5.f,
                               ._twistMinDegrees = -10.f,
                               ._twistMaxDegrees = 10.f,
                               ._parent          = to_base( thigh ) };

                at( isLeft ? Bone::LEFT_FOOT : Bone::RIGHT_FOOT ) = { ._halfExtents     = { 0.045f, 0.035f, 0.125f },
                                                                      ._shapeOffset     = { 0.f, -0.055f, -0.045f },
                                                                      ._jointInParent   = { 0.f, -0.43f, 0.f },
                                                                      ._mass            = 1.f,
                                                                      ._swingXDegrees   = 40.f,
                                                                      ._swingZDegrees   = 15.f,
                                                                      ._twistMinDegrees = -10.f,
                                                                      ._twistMaxDegrees = 10.f,
                                                                      ._parent          = to_base( shin ),
                                                                      ._shape           = PhysicsRagdollShape::BOX };
            }
            return parts;
        }

        [[nodiscard]] Pose PoseOf( const Parts& parts, const Bends& bends, const float3& hips, const quatf& facing = {} )
        {
            Pose pose{};
            pose[0]._position    = hips;
            pose[0]._orientation = facing * BendForward( bends[0] );
            for ( size_t i = 1u; i < BONE_COUNT; ++i )
            {
                const PhysicsRagdollPose& parent = pose[to_size( parts[i]._parent )];
                pose[i]._orientation = parent._orientation * BendForward( bends[i] );
                pose[i]._position    = parent._position + parent._orientation * parts[i]._jointInParent - pose[i]._orientation * parts[i]._joint;
            }
            return pose;
        }

        [[nodiscard]] Pose Standing( const Parts& parts, const float3& feet )
        {
            return PoseOf( parts, {}, feet + float3{ 0.f, STANDING_HIP_HEIGHT, 0.f } );
        }

        [[nodiscard]] Pose Crouched( const Parts& parts, const float3& feet )
        {
            Bends bends{};
            bends[to_base( Bone::WAIST )] = -15.f;
            bends[to_base( Bone::CHEST )] = -20.f;
            for ( const Bone thigh : { Bone::LEFT_THIGH, Bone::RIGHT_THIGH } )
            {
                bends[to_base( thigh )]      = 100.f;
                bends[to_base( thigh ) + 1u] = -130.f;
                bends[to_base( thigh ) + 2u] = 30.f;
            }
            for ( const Bone upperArm : { Bone::LEFT_UPPER_ARM, Bone::RIGHT_UPPER_ARM } )
            {
                bends[to_base( upperArm )]      = 30.f;
                bends[to_base( upperArm ) + 1u] = 100.f;
            }
            return PoseOf( parts, bends, feet + float3{ 0.f, 0.55f, 0.f } );
        }

        /// Every part half as far again from the hips as its joints allow, and turned out of its limits
        [[nodiscard]] Pose Stretched( const Parts& parts, const float3& feet )
        {
            Pose pose = Standing( parts, feet + float3{ 0.f, 0.5f, 0.f } );
            for ( size_t i = 1u; i < BONE_COUNT; ++i )
            {
                pose[i]._position    = pose[0]._position + ( pose[i]._position - pose[0]._position ) * 1.5f;
                pose[i]._orientation = quatf( WORLD_Z_AXIS, Angle::to_RADIANS( Angle::DEGREES_F( i % 2u == 0u ? 60.f : -45.f ) ) ) * pose[i]._orientation;
            }
            return pose;
        }

        /// Largest distance between the two sides of a joint
        [[nodiscard]] F32 WidestJointGap( const Parts& parts, const Pose& pose )
        {
            F32 widest = 0.f;
            for ( size_t i = 1u; i < BONE_COUNT; ++i )
            {
                const PhysicsRagdollPose& parent = pose[to_size( parts[i]._parent )];
                const float3 inParent = parent._position + parent._orientation * parts[i]._jointInParent;
                const float3 inPart   = pose[i]._position + pose[i]._orientation * parts[i]._joint;
                widest = std::max( widest, ( inParent - inPart ).length() );
            }
            return widest;
        }

        /// How far the figure reaches against a world axis: its lowest point for the Y axis
        [[nodiscard]] F32 LowestAlong( const Parts& parts, const Pose& pose, const float3& axis )
        {
            F32 lowest = std::numeric_limits<F32>::max();
            for ( size_t i = 0u; i < BONE_COUNT; ++i )
            {
                const float3& halfExtents = parts[i]._halfExtents;
                const quatf& orientation  = pose[i]._orientation;
                const auto reach = [&axis, &orientation]( const float3& partAxis, const F32 length )
                {
                    return std::abs( Dot( orientation * partAxis, axis ) ) * length;
                };
                const F32 extent = parts[i]._shape == PhysicsRagdollShape::BOX
                                       ? reach( WORLD_X_AXIS, halfExtents.x ) + reach( WORLD_Y_AXIS, halfExtents.y ) + reach( WORLD_Z_AXIS, halfExtents.z )
                                       : reach( WORLD_Y_AXIS, halfExtents.y - halfExtents.x ) + halfExtents.x;
                const float3 centre = pose[i]._position + orientation * parts[i]._shapeOffset;
                lowest = std::min( lowest, Dot( centre, axis ) - extent );
            }
            return lowest;
        }

        [[nodiscard]] bool IsFinite( const Pose& pose )
        {
            return std::ranges::all_of( pose, []( const PhysicsRagdollPose& part )
            {
                return std::isfinite( part._position.length() ) && std::isfinite( part._orientation.magnituteSQ() );
            } );
        }

        [[nodiscard]] F32 LargestDistance( const Pose& first, const Pose& second )
        {
            F32 largest = 0.f;
            for ( size_t i = 0u; i < BONE_COUNT; ++i )
            {
                largest = std::max( largest, ( first[i]._position - second[i]._position ).length() );
            }
            return largest;
        }

        [[nodiscard]] Pose Read( const PhysicsRagdoll& ragdoll )
        {
            Pose pose{};
            REQUIRE( ragdoll.readPose( pose ) );
            REQUIRE( IsFinite( pose ) );
            return pose;
        }

        [[nodiscard]] PhysicsRagdoll_uptr CreateHuman( PhysicsAPIWrapper& physics, const Parts& parts )
        {
            PhysicsRagdoll_uptr ragdoll = physics.createRagdoll( { ._parts = parts } );
            REQUIRE( ragdoll != nullptr );
            return ragdoll;
        }

        /// A flat grid of one-sided triangles, spanned by two edges from a corner and solid from the side of cross( v, u )
        void AddMeshGrid( JoltTestWorld& world, const float3& corner, const float3& u, const float3& v )
        {
            constexpr U32 cells = 40u;
            const auto at = [&corner, &u, &v]( const U32 i, const U32 j )
            {
                return corner + u * ( to_F32( i ) / cells ) + v * ( to_F32( j ) / cells );
            };
            vector<float3> triangles;
            for ( U32 i = 0u; i < cells; ++i )
            {
                for ( U32 j = 0u; j < cells; ++j )
                {
                    for ( const float3& point : { at( i, j ), at( i, j + 1u ), at( i + 1u, j + 1u ), at( i, j ), at( i + 1u, j + 1u ), at( i + 1u, j ) } )
                    {
                        triangles.push_back( point );
                    }
                }
            }
            REQUIRE( world.bodies().addMesh( triangles ) != JoltTestBodies::INVALID_BODY );
        }

        void AddMeshFloor( JoltTestWorld& world )
        {
            AddMeshGrid( world, { -20.f, 0.f, -20.f }, { 40.f, 0.f, 0.f }, { 0.f, 0.f, 40.f } );
        }

        /// Ticks until the ragdoll rests, or MAX_SETTLE_TICKS. Checks the joints from the given tick on.
        U32 TickUntilRest( JoltTestWorld& world,
                           const PhysicsRagdoll& ragdoll,
                           const Parts& parts,
                           const U32 jointsHoldFrom,
                           const F32 jointTolerance )
        {
            F32 widestGap = 0.f;
            U32 ticks = 0u;
            while ( ticks < MAX_SETTLE_TICKS && !ragdoll.isAtRest() )
            {
                world.tick( 1u );
                ++ticks;
                const Pose pose = Read( ragdoll );
                if ( ticks >= jointsHoldFrom )
                {
                    widestGap = std::max( widestGap, WidestJointGap( parts, pose ) );
                }
            }
            CHECK( widestGap < jointTolerance );
            return ticks;
        }
    } // namespace

    TEST_CASE( "Ragdoll descriptions and starts are validated", "[physics][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Parts parts = HumanParts();
        PhysicsRagdollDescription description{ ._parts = parts };
        REQUIRE( FindRagdollError( description ) == nullptr );

        PhysicsRagdollPart& shin = parts[to_base( Bone::LEFT_SHIN )];

        SECTION( "Part count" )
        {
            description._parts = {};
            CHECK( FindRagdollError( description ) != nullptr );
            const PhysicsRagdollPart child{ ._parent = 0 };
            vector<PhysicsRagdollPart> limbs( Config::Physics::MAX_RAGDOLL_PARTS, child );
            limbs.front()._parent = -1;
            description._parts = limbs;
            REQUIRE( FindRagdollError( description ) == nullptr );
            limbs.push_back( child );
            description._parts = limbs;
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Second root" )
        {
            shin._parent = -1;
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Parent after its child" )
        {
            shin._parent = to_base( Bone::RIGHT_FOOT );
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Size" )
        {
            shin._halfExtents.y = GENERATE( 0.f, 1e30f, std::numeric_limits<F32>::infinity() );
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Capsule" )
        {
            shin._halfExtents.y = shin._halfExtents.x;
            CHECK( FindRagdollError( description ) == nullptr );
            shin._halfExtents.y = 0.5f * shin._halfExtents.x;
            CHECK( FindRagdollError( description ) != nullptr );
            shin._shape = PhysicsRagdollShape::BOX;
            CHECK( FindRagdollError( description ) == nullptr );
        }
        SECTION( "Mass" )
        {
            shin._mass = GENERATE( 0.f, -1.f, 1e-30f, 1e30f, std::numeric_limits<F32>::quiet_NaN() );
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Limits" )
        {
            shin._twistMinDegrees = GENERATE( 5.f, -181.f, std::numeric_limits<F32>::quiet_NaN() );
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Offsets" )
        {
            shin._joint.y = GENERATE( -1e30f, std::numeric_limits<F32>::infinity() );
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Friction" )
        {
            description._jointFriction = GENERATE( -1.f, 1e30f );
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Damping" )
        {
            description._angularDamping = GENERATE( -1.f, 1e30f );
            CHECK( FindRagdollError( description ) != nullptr );
        }
        SECTION( "Start" )
        {
            Pose pose = Standing( parts, float3{ 0.f } );
            PhysicsRagdollStart start{ ._pose = pose };
            CHECK( IsValidRagdollStart( start, BONE_COUNT ) );
            CHECK_FALSE( IsValidRagdollStart( start, BONE_COUNT + 1u ) );
            start._impulsePart = to_U32( BONE_COUNT );
            CHECK_FALSE( IsValidRagdollStart( start, BONE_COUNT ) );
            start._impulsePart = 0u;
            start._velocity.x = std::numeric_limits<F32>::quiet_NaN();
            CHECK_FALSE( IsValidRagdollStart( start, BONE_COUNT ) );
            start._velocity.x = 0.f;
            std::array<float3, BONE_COUNT> pushes{};
            start._partVelocities = pushes;
            CHECK( IsValidRagdollStart( start, BONE_COUNT ) );
            pushes[2].z = std::numeric_limits<F32>::infinity();
            CHECK_FALSE( IsValidRagdollStart( start, BONE_COUNT ) );
            pushes[2].z = 0.f;
            start._partVelocities = std::span{ pushes }.first( 3u );
            CHECK_FALSE( IsValidRagdollStart( start, BONE_COUNT ) );
            start._partVelocities = {};
            pose[3]._position.x = 1e30f;
            CHECK_FALSE( IsValidRagdollStart( start, BONE_COUNT ) );
            pose[3]._position.x = 0.f;
            CHECK( IsValidRagdollStart( start, BONE_COUNT ) );
            pose[3]._orientation.set( 0.f, 0.f, 0.f, 0.f );
            CHECK_FALSE( IsValidRagdollStart( start, BONE_COUNT ) );
        }
    }

    TEST_CASE( "A dropped figure comes to rest on the floor", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        JoltTestWorld world;
        AddMeshFloor( world );
        const PhysicsRagdoll_uptr ragdoll = CreateHuman( world.jolt(), parts );

        const float3 feet{ 0.f, 0.02f, 0.f };
        Pose pose{};
        float3 push{ 0.f };
        // Joints that start apart get half a second to close
        U32 jointsHoldFrom = 1u;
        // Enough to tip it over; left alone it could balance on its feet
        float3 velocity{ 0.f };
        SECTION( "Standing" )
        {
            pose = Standing( parts, feet );
            velocity = { 0.3f, 0.f, -0.4f };
        }
        SECTION( "Standing, shot in the chest" )
        {
            pose = Standing( parts, feet );
            push = { 30.f, 0.f, 120.f };
        }
        SECTION( "Crouched" )
        {
            pose = Crouched( parts, feet );
        }
        SECTION( "Badly stretched" )
        {
            pose = Stretched( parts, feet );
            jointsHoldFrom = SIMULATED_TICKS_PER_SECOND / 2u;
        }

        REQUIRE( ragdoll->start( { ._pose         = pose,
                                   ._velocity     = velocity,
                                   ._impulse      = push,
                                   ._impulsePoint = pose[to_base( Bone::CHEST )]._position,
                                   ._impulsePart  = to_base( Bone::CHEST ) } ) );
        CHECK_FALSE( ragdoll->isAtRest() );

        const U32 ticks = TickUntilRest( world, *ragdoll, parts, jointsHoldFrom, MOVING_JOINT_TOLERANCE );
        CAPTURE( ticks );
        CHECK( ragdoll->isAtRest() );

        const Pose resting = Read( *ragdoll );
        const F32 lowest = LowestAlong( parts, resting, WORLD_Y_AXIS );
        CHECK( lowest > -FLOOR_TOLERANCE );
        CHECK( lowest < FLOOR_TOLERANCE );
        CHECK( WidestJointGap( parts, resting ) < RESTING_JOINT_TOLERANCE );
        // Lying down, not balancing on its feet
        CHECK( resting[to_base( Bone::CHEST )]._position.y < 0.8f );
    }

    TEST_CASE( "A figure thrown hard stays on its side of a mesh floor and wall", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        JoltTestWorld world;
        AddMeshFloor( world );
        // Faces +Z, one centimetre in front of the figure's toes
        constexpr F32 wallZ = -0.18f;
        AddMeshGrid( world, { -20.f, -1.f, wallZ }, { 0.f, 20.f, 0.f }, { 40.f, 0.f, 0.f } );
        const PhysicsRagdoll_uptr ragdoll = CreateHuman( world.jolt(), parts );

        const float3 velocity = GENERATE( float3{ 0.f, 0.f, -10.f }, float3{ 0.f, -40.f, -40.f } );
        CAPTURE( velocity.y, velocity.z );
        const Pose pose = Standing( parts, { 0.f, 0.02f, 0.f } );
        REQUIRE( ragdoll->start( { ._pose         = pose,
                                   ._velocity     = velocity,
                                   ._impulse      = { 0.f, 0.f, -200.f },
                                   ._impulsePoint = pose[to_base( Bone::HEAD )]._position,
                                   ._impulsePart  = to_base( Bone::HEAD ) } ) );

        for ( U32 i = 0u; i < MAX_SETTLE_TICKS && !ragdoll->isAtRest(); ++i )
        {
            world.tick( 1u );
            const Pose moving = Read( *ragdoll );
            CAPTURE( i );
            // At these speeds a thin limb can sink in for a few ticks. One that passed through goes on falling or hangs
            // from its joints on the wrong side, which the check at rest finds.
            constexpr F32 maxDepth = 0.25f;
            for ( size_t part = 0u; part < BONE_COUNT; ++part )
            {
                CAPTURE( part );
                const float3 centre = moving[part]._position + moving[part]._orientation * parts[part]._shapeOffset;
                REQUIRE( centre.y > -maxDepth );
                REQUIRE( centre.z > wallZ - maxDepth );
            }
        }
        CHECK( ragdoll->isAtRest() );
        const Pose resting = Read( *ragdoll );
        CHECK( LowestAlong( parts, resting, WORLD_Y_AXIS ) > -FLOOR_TOLERANCE );
        CHECK( LowestAlong( parts, resting, WORLD_Z_AXIS ) > wallZ - FLOOR_TOLERANCE );
    }

    TEST_CASE( "A push on every part throws a figure away from a blast", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        JoltTestWorld world;
        AddMeshFloor( world );
        const PhysicsRagdoll_uptr ragdoll = CreateHuman( world.jolt(), parts );

        const Pose pose = Standing( parts, { 0.f, 0.02f, 0.f } );
        const auto centreOf = [&parts]( const Pose& figure, const size_t part )
        {
            return figure[part]._position + figure[part]._orientation * parts[part]._shapeOffset;
        };

        // Beside the left foot and just below the floor, fading out over 3 m
        const float3 blast{ -1.f, -0.2f, 0.f };
        std::array<float3, BONE_COUNT> pushes{};
        for ( size_t i = 0u; i < BONE_COUNT; ++i )
        {
            const float3 away  = centreOf( pose, i ) - blast;
            const F32 distance = away.length();
            pushes[i] = away * ( 9.f * std::max( 1.f - distance / 3.f, 0.f ) / distance ) + float3{ 0.f, 2.f, 0.f };
        }
        REQUIRE( ragdoll->start( { ._pose = pose, ._partVelocities = pushes } ) );

        world.tick( 1u );
        const Pose thrown = Read( *ragdoll );
        const auto moved = [&centreOf, &thrown, &pose]( const Bone bone )
        {
            return ( centreOf( thrown, to_base( bone ) ) - centreOf( pose, to_base( bone ) ) ).length();
        };
        CHECK( moved( Bone::LEFT_SHIN ) > 1.05f * moved( Bone::HEAD ) );
        CHECK( moved( Bone::LEFT_SHIN ) > moved( Bone::RIGHT_SHIN ) );

        world.tick( 14u );
        const Pose flying = Read( *ragdoll );
        CHECK( flying[to_base( Bone::PELVIS )]._position.x > pose[to_base( Bone::PELVIS )]._position.x + 0.3f );
        CHECK( flying[to_base( Bone::PELVIS )]._position.y > pose[to_base( Bone::PELVIS )]._position.y + 0.3f );

        const U32 ticks = TickUntilRest( world, *ragdoll, parts, 1u, MOVING_JOINT_TOLERANCE );
        CAPTURE( ticks );
        CHECK( ragdoll->isAtRest() );
        const Pose resting = Read( *ragdoll );
        CHECK( resting[to_base( Bone::PELVIS )]._position.x > pose[to_base( Bone::PELVIS )]._position.x + 0.5f );
        CHECK( LowestAlong( parts, resting, WORLD_Y_AXIS ) > -FLOOR_TOLERANCE );
    }

    TEST_CASE( "Ragdoll joints bend only within their limits", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        world.jolt().applySceneSettings( { ._gravity = VECTOR3_ZERO } );

        // Two rods end to end along Y, the lower one free to swing 30 degrees about X, 50 about Z and to twist by 20
        std::array<PhysicsRagdollPart, 2u> parts{};
        parts[0] = { ._halfExtents = { 0.05f, 0.25f, 0.05f }, ._mass = 100.f };
        parts[1] = { ._halfExtents     = { 0.05f, 0.25f, 0.05f },
                     ._shapeOffset     = { 0.f, -0.25f, 0.f },
                     ._jointInParent   = { 0.f, -0.25f, 0.f },
                     ._swingXDegrees   = 30.f,
                     ._swingZDegrees   = 50.f,
                     ._twistMinDegrees = -20.f,
                     ._twistMaxDegrees = 20.f,
                     ._parent          = 0 };
        F32 restDegrees = 0.f;
        SECTION( "From a straight rest" )
        {
        }
        SECTION( "From a bent rest" )
        {
            restDegrees = 25.f;
            parts[1]._restRotation = BendForward( restDegrees );
        }

        PhysicsRagdoll_uptr ragdoll = world.jolt().createRagdoll( { ._parts = parts, ._jointFriction = 0.f, ._angularDamping = 0.f } );
        REQUIRE( ragdoll != nullptr );

        const auto swingAfterPush = [&world, &ragdoll, &parts]( const float3& direction )
        {
            std::array<PhysicsRagdollPose, 2u> pose{};
            pose[1]._orientation = parts[1]._restRotation;
            pose[1]._position    = { 0.f, -0.25f, 0.f };
            const float3 end = pose[1]._position + pose[1]._orientation * float3{ 0.f, -0.5f, 0.f };
            REQUIRE( ragdoll->start( { ._pose = pose, ._impulse = direction, ._impulsePoint = end, ._impulsePart = 1u } ) );
            float2 widest{ 0.f };
            for ( U32 i = 0u; i < 2u * SIMULATED_TICKS_PER_SECOND; ++i )
            {
                world.tick( 1u );
                REQUIRE( ragdoll->readPose( pose ) );
                // The lower rod's direction, seen from the upper rod's rest frame
                const float3 rod = ( pose[0]._orientation * parts[1]._restRotation ).inverse() * ( pose[1]._orientation * float3{ 0.f, -1.f, 0.f } );
                const F32 aboutX = to_F32( Angle::to_DEGREES( Angle::RADIANS_F( std::atan2( -rod.z, -rod.y ) ) ) );
                const F32 aboutZ = to_F32( Angle::to_DEGREES( Angle::RADIANS_F( std::atan2( rod.x, -rod.y ) ) ) );
                widest.x = std::max( widest.x, std::abs( aboutX ) );
                widest.y = std::max( widest.y, std::abs( aboutZ ) );
            }
            return widest;
        };

        CAPTURE( restDegrees );
        CHECK( swingAfterPush( { 0.f, 0.f, -20.f } ).x == Catch::Approx( 30.f ).margin( 8.f ) );
        CHECK( swingAfterPush( { 0.f, 0.f, 20.f } ).x == Catch::Approx( 30.f ).margin( 8.f ) );
        CHECK( swingAfterPush( { 20.f, 0.f, 0.f } ).y == Catch::Approx( 50.f ).margin( 8.f ) );
    }

    TEST_CASE( "Ragdoll joints twist only within their limits, each way by its own", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        world.jolt().applySceneSettings( { ._gravity = VECTOR3_ZERO } );

        // Two blocks end to end along Y; the lower one can only twist, 10 degrees one way and 40 the other
        const quatf restRotation = BendForward( GENERATE( 0.f, 25.f ) );
        std::array<PhysicsRagdollPart, 2u> parts{};
        parts[0] = { ._halfExtents = { 0.2f, 0.25f, 0.2f }, ._mass = 10.f, ._shape = PhysicsRagdollShape::BOX };
        parts[1] = { ._restRotation    = restRotation,
                     ._halfExtents     = { 0.2f, 0.25f, 0.2f },
                     ._shapeOffset     = { 0.f, -0.25f, 0.f },
                     ._jointInParent   = { 0.f, -0.25f, 0.f },
                     ._mass            = 10.f,
                     ._twistMinDegrees = -10.f,
                     ._twistMaxDegrees = 40.f,
                     ._parent          = 0,
                     ._shape           = PhysicsRagdollShape::BOX };
        const PhysicsRagdoll_uptr ragdoll = world.jolt().createRagdoll( { ._parts = parts, ._jointFriction = 0.f, ._angularDamping = 0.f } );
        REQUIRE( ragdoll != nullptr );

        // Smallest and largest twist after a sideways push on an arm of half a metre, which turns the lower block
        const auto twistAfterPush = [&world, &ragdoll, &restRotation]( const F32 push )
        {
            std::array<PhysicsRagdollPose, 2u> pose{};
            pose[1]._orientation = restRotation;
            pose[1]._position    = { 0.f, -0.25f, 0.f };
            REQUIRE( ragdoll->start( { ._pose         = pose,
                                       ._impulse      = restRotation * float3{ 0.f, 0.f, -push },
                                       ._impulsePoint = pose[1]._position + restRotation * float3{ 0.5f, -0.25f, 0.f },
                                       ._impulsePart  = 1u } ) );
            float2 range{ 0.f };
            for ( U32 i = 0u; i < 2u * SIMULATED_TICKS_PER_SECOND; ++i )
            {
                world.tick( 1u );
                REQUIRE( ragdoll->readPose( pose ) );
                const quatf turn = ( pose[0]._orientation * restRotation ).inverse() * pose[1]._orientation;
                const F32 sign   = turn.W() < 0.f ? -1.f : 1.f;
                const F32 twist  = to_F32( Angle::to_DEGREES( Angle::RADIANS_F( 2.f * std::atan2( sign * turn.Y(), sign * turn.W() ) ) ) );
                range.x = std::min( range.x, twist );
                range.y = std::max( range.y, twist );
            }
            return range;
        };

        CHECK( twistAfterPush( 1.6f ).y == Catch::Approx( 40.f ).margin( 6.f ) );
        CHECK( twistAfterPush( -1.6f ).x == Catch::Approx( -10.f ).margin( 6.f ) );
    }

    TEST_CASE( "A ragdoll weighs as much as its parts and never blocks", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        JoltTestWorld world;
        const PhysicsRagdoll_uptr ragdoll = CreateHuman( world.jolt(), parts );

        F32 described = 0.f;
        for ( const PhysicsRagdollPart& part : parts )
        {
            described += part._mass;
        }

        const JoltTestBodies::NonBlockingTotals built = world.bodies().nonBlockingTotals();
        CHECK( built._count == BONE_COUNT );
        CHECK( world.jolt().bodyCounts()._bodies == BONE_COUNT );
        CHECK( built._mass == Catch::Approx( described ).epsilon( 0.001f ) );
    }

    TEST_CASE( "A ragdoll parks, restarts clean and stands still while paused", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        JoltTestWorld world;
        world.addGround();
        const U32 bodiesBefore = world.jolt().bodyCounts()._bodies;
        PhysicsRagdoll_uptr ragdoll = CreateHuman( world.jolt(), parts );

        Pose pose{};
        CHECK( ragdoll->partCount() == BONE_COUNT );
        CHECK( ragdoll->isParked() );
        CHECK_FALSE( ragdoll->isAtRest() );
        CHECK_FALSE( ragdoll->readPose( pose ) );
        CHECK( world.jolt().bodyCounts()._bodies == bodiesBefore + BONE_COUNT );
        CHECK( world.jolt().bodyCounts()._activeBodies == 0u );

        const Pose high = Standing( parts, { 0.f, 5.f, 0.f } );
        const auto fall = [&world, &ragdoll, &high]() -> Pose
        {
            REQUIRE( ragdoll->start( { ._pose = high } ) );
            world.tick( 20u );
            return Read( *ragdoll );
        };
        const Pose firstFall = fall();

        SECTION( "Parking stops the simulation of every part" )
        {
            ragdoll->park();
            CHECK( ragdoll->isParked() );
            CHECK( world.jolt().bodyCounts()._activeBodies == 0u );
            world.tick( 5u );
            CHECK_FALSE( ragdoll->readPose( pose ) );
            ragdoll->park();
            CHECK( ragdoll->isParked() );
        }

        SECTION( "A restart keeps nothing of the last run" )
        {
            const Pose low = Crouched( parts, { 8.f, 0.f, 3.f } );
            REQUIRE( ragdoll->start( { ._pose         = low,
                                       ._velocity     = { 9.f, 6.f, -4.f },
                                       ._impulse      = { 0.f, 300.f, 0.f },
                                       ._impulsePoint = low[3]._position,
                                       ._impulsePart  = 3u } ) );
            world.tick( 30u );
            const bool parkFirst = GENERATE( true, false );
            if ( parkFirst )
            {
                ragdoll->park();
            }
            CHECK( LargestDistance( fall(), firstFall ) < 0.01f );
        }

        SECTION( "A start that fails leaves the run alone" )
        {
            CHECK_FALSE( ragdoll->start( { ._pose = std::span{ high }.first( 3u ) } ) );
            CHECK_FALSE( ragdoll->isParked() );
            CHECK( LargestDistance( Read( *ragdoll ), firstFall ) == 0.f );
        }

        SECTION( "Zero time changes nothing, now or later" )
        {
            for ( U32 i = 0u; i < 10u; ++i )
            {
                world.jolt().frameStartedInternal( 0u );
                world.jolt().frameEndedInternal( 0u );
            }
            CHECK( LargestDistance( Read( *ragdoll ), firstFall ) == 0.f );
            CHECK_FALSE( ragdoll->isAtRest() );
            world.tick( 10u );
            const Pose paused = Read( *ragdoll );

            REQUIRE( ragdoll->start( { ._pose = high } ) );
            world.tick( 30u );
            CHECK( LargestDistance( paused, Read( *ragdoll ) ) < 0.01f );
        }

        SECTION( "Its bodies go with it" )
        {
            ragdoll.reset();
            CHECK( world.jolt().bodyCounts()._bodies == bodiesBefore );
        }
    }

    TEST_CASE( "A ragdoll outlives its physics world and one without room is refused", "[physics][jolt][ragdoll]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        const Pose pose = Standing( parts, float3{ 0.f } );

        Application app;
        PlatformContext context{ app };
        context.config().physics.maxBodies = BONE_COUNT + 3u;
        PhysicsJolt jolt{ context };
        CHECK( jolt.createRagdoll( { ._parts = parts } ) == nullptr );

        REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
        const PhysicsRagdoll_uptr ragdoll = CreateHuman( jolt, parts );
        CHECK( jolt.createRagdoll( { ._parts = parts } ) == nullptr );
        CHECK( jolt.createRagdoll( {} ) == nullptr );
        CHECK( jolt.bodyCounts()._bodies == BONE_COUNT );

        REQUIRE( ragdoll->start( { ._pose = pose } ) );
        SECTION( "Closed" )
        {
            CHECK( jolt.closePhysicsAPI() );
        }
        SECTION( "Replaced by a second start of the backend" )
        {
            REQUIRE( jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
            CHECK( jolt.bodyCounts()._bodies == 0u );
        }
        CHECK( ragdoll->isParked() );
        CHECK_FALSE( ragdoll->start( { ._pose = pose } ) );
    }

    TEST_CASE( "Characters, moving bodies and queries do not notice a ragdoll", "[physics][jolt][ragdoll]" )
    {
        using Box   = PhysicsJoltRayTestAccess::CharacterProbeBox;
        using Setup = PhysicsJoltRayTestAccess::CharacterProbeSetup;

        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        JoltTestWorld world;
        const PhysicsRagdoll_uptr ragdoll = CreateHuman( world.jolt(), parts );

        Setup setup{};
        setup._boxes        = { Box{ ._center = { 0.f, -0.5f, 0.f }, ._halfExtents = { 50.f, 0.5f, 50.f } } };
        setup._walkVelocity = { 0.f, 0.f, 3.f };
        const auto alone = PhysicsJoltRayTestAccess::probeCharacter( world.jolt(), setup );
        REQUIRE( alone._valid );

        REQUIRE( ragdoll->start( { ._pose = Standing( parts, { 0.f, 0.02f, 1.f } ) } ) );
        const auto withRagdoll = PhysicsJoltRayTestAccess::probeCharacter( world.jolt(), setup );
        REQUIRE( withRagdoll._valid );
        CHECK( withRagdoll._finalPosition == alone._finalPosition );
        CHECK( withRagdoll._finalVelocity == alone._finalVelocity );

        world.addGround();
        REQUIRE( ragdoll->start( { ._pose = Standing( parts, { 0.f, 0.02f, 0.f } ) } ) );
        const U32 box = world.addBox( JoltTestBodyKind::MOVING, { 0.f, 3.f, 0.f }, float3{ 0.5f } );
        world.tick( MAX_SETTLE_TICKS );
        CHECK( world.position( box ).x == Catch::Approx( 0.f ).margin( 0.01f ) );
        CHECK( world.position( box ).y == Catch::Approx( 0.5f ).margin( 0.03f ) );

        const Pose resting = Read( *ragdoll );
        const float3& hips = resting[0]._position;
        // The ray really crosses a part, on the non-blocking layer
        REQUIRE( world.bodies().crossesNonBlocking( { hips.x, 10.f, hips.z }, { hips.x, 0.01f, hips.z } ) );

        Ray ray{};
        ray._origin    = float4{ hips.x, 10.f, hips.z, 1.f };
        ray._direction = float4{ 0.f, -1.f, 0.f, 0.f };
        PhysicsRayQueryScratch scratch;
        vector<SGNRayResult> hits;
        for ( const PhysicsQueryScope scope : { PhysicsQueryScope::DEFAULT, PhysicsQueryScope::WITH_NON_BLOCKING } )
        {
            CHECK( world.jolt().intersect( ray, float2{ 0.f, 9.99f }, hits, scratch, scope ) == PhysicsQueryStatus::EXECUTED );
            CHECK( hits.empty() );
        }
        // The blast reaches the box and every part, but counts and pushes only the box
        CHECK( world.jolt().applyRadialImpulse( hips, 2.f, 10000.f, 10.f ) == 1u );
        CHECK( world.bodies().speed( box ) > 0.5f );
        world.tick( 1u );
        CHECK( ragdoll->isAtRest() );
    }

#if DVD_ALLOCATION_TRACKING
    TEST_CASE( "Ragdolls allocate nothing of ours after creation", "[physics][jolt][ragdoll][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const Parts parts = HumanParts();
        const Pose first  = Standing( parts, { 0.f, 0.02f, 0.f } );
        const Pose second = Crouched( parts, { 3.f, 1.f, 0.f } );
        JoltTestWorld world;
        world.addGround();
        const PhysicsRagdoll_uptr ragdoll = CreateHuman( world.jolt(), parts );

        Pose pose{};
        // The backend's own per-tick lists reach their size in the first run
        REQUIRE( ragdoll->start( { ._pose = first } ) );
        world.tick( 5u );

        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT { Attorney::AllocationTrackerTest::ResetSession(); };
        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        ragdoll->park();
        const bool started = ragdoll->start( { ._pose = second } );
        world.tick( MAX_SETTLE_TICKS );
        const bool read = ragdoll->readPose( pose );
        const bool atRest = ragdoll->isAtRest();
        Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
        {
            Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
        }
        const Memory::FrameAllocationSnapshot snapshot = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );

        CHECK( started );
        CHECK( read );
        CHECK( atRest );
        CHECK( snapshot._valid );
        CHECK( snapshot._disallowed._count == 0u );
    }
#endif
} // namespace Divide
