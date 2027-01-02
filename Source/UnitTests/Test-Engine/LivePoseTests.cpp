// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/AnimationComponent.h"
#include "Geometry/Animations/Headers/GreyboxCharacter.h"
#include "Geometry/Animations/Headers/SkinBounds.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "UnitTests/Test-Engine/AnimationTestAccess.h"

namespace Divide
{
    using namespace Animation;

    namespace
    {
        using Access  = Attorney::AnimationSystemTestAccess;
        using Pose    = vector<JointTransform>;
        using Palette = vector<mat4<F32>>;

        constexpr F32 TICK_MILLISECONDS = 16.f;

        struct PlatformScope
        {
            PlatformScope()
            {
                platformInitRunListener::PlatformInit();
            }
        };

        struct TickShareScope
        {
            ~TickShareScope()
            {
                GFXDevice::FrameInterpolationFactor( _previous );
            }

            const D64 _previous = GFXDevice::FrameInterpolationFactor();
        };

        /// Two parts of one greybox character
        struct LiveFixture
        {
            LiveFixture()
            {
                GreyboxCharacter character = BuildGreyboxCharacter( {} );
                Attorney::SceneAnimatorTestAccess::RegisterAnimations( _animator, MOV( character._clips ) );
                REQUIRE( _animator.init( _context, MOV( character._root ) ) );

                SkinBoundsBuilder builder( skeleton().inverseBind() );
                for ( size_t v = 0u; v < character._positions.size(); ++v )
                {
                    builder.add( character._positions[v], character._boneIndices[v], character._boneWeights[v] );
                }
                builder.finish( 0.f, {}, _bounds );
                _bounds._clipBounds.assign( _animator.clips().size(), BoundingBox{ float3{ -1.f }, float3{ 1.f } } );

                for ( AnimationComponent* const part : _parts )
                {
                    part->setAnimator( &_animator );
                    part->setSkinBounds( &_bounds );
                }
                Access::SetComponents( _system, { &_body, &_prop } );
            }

            [[nodiscard]] const Skeleton& skeleton() const { return _animator.skeleton(); }

            /// The bind pose with every joint but the root turned
            [[nodiscard]] Pose turned( const F32 degrees, const float3& axis = WORLD_X_AXIS ) const
            {
                const std::span<const JointTransform> bind = skeleton().bindPose();
                Pose ret( bind.data(), bind.data() + bind.size() );
                for ( size_t joint = 1u; joint < ret.size(); ++joint )
                {
                    ret[joint]._rotation = ret[joint]._rotation * quatf{ axis, Angle::to_RADIANS( Angle::DEGREES_F{ degrees } ) };
                }
                return ret;
            }

            [[nodiscard]] Palette palette( const Pose& pose ) const
            {
                PoseEvaluator evaluator;
                evaluator.evaluate( skeleton(), std::span<const JointTransform>{ pose.data(), pose.size() } );
                return Palette( evaluator.palette().data(), evaluator.palette().data() + evaluator.palette().size() );
            }

            [[nodiscard]] Palette blended( const Pose& from, const Pose& to, const F32 weight ) const
            {
                Pose pose( from.size() );
                BlendPoses( from, to, weight, pose );
                return palette( pose );
            }

            [[nodiscard]] Palette halfway( const Pose& from, const Pose& to ) const
            {
                return blended( from, to, 0.5f );
            }

            void show( const Pose& pose )
            {
                REQUIRE( Access::SetPose( _parts, { pose.data(), pose.size() } ) );
            }

            void step()
            {
                _system.PreUpdate( TICK_MILLISECONDS );
                _system.Update( TICK_MILLISECONDS );
            }

            /// The palette that this frame draws
            [[nodiscard]] Palette draw( const D64 tickShare )
            {
                GFXDevice::FrameInterpolationFactor( tickShare );
                _table.beginFrame();
                _body.requestSkinPalette( _table );
                _prop.requestSkinPalette( _table );
                CHECK( _table.jobs().size() == 1u );
                CHECK( _body.pose() == _prop.pose() );
                CHECK( _body.skinPaletteOffset() == _prop.skinPaletteOffset() );

                const std::span<const float4> values = _table.buildAll();
                Palette ret( skeleton().paletteSize() );
                REQUIRE( _body.skinPaletteOffset() + ret.size() * 4u <= values.size() );
                std::memcpy( ret.data(), values.data() + _body.skinPaletteOffset(), ret.size() * sizeof( mat4<F32> ) );
                return ret;
            }

            // Every member below needs an initialised platform
            PlatformScope _platform{};
            platformInitRunListener::LocalizationScope _localization{};
            TickShareScope _tickShare{};
            Application     _app{};
            PlatformContext _context{ _app };
            ECS::ECSEngine  _engine{};
            AnimationSystem _system{ _engine, _context };
            SceneAnimator   _animator{ false };
            SkinBounds      _bounds{};
            AnimationComponent _body{ nullptr, _context };
            AnimationComponent _prop{ nullptr, _context };
            std::array<AnimationComponent*, 2u> _parts{ &_body, &_prop };
            SkinPaletteTable _table;
        };

        [[nodiscard]] bool SamePalette( const Palette& a, const Palette& b )
        {
            return std::equal( a.begin(), a.end(), b.begin(), b.end(), []( const mat4<F32>& x, const mat4<F32>& y )
            {
                return x.compare( y, 1e-3f );
            } );
        }

        [[nodiscard]] bool Holds( const BoundingBox& box, const BoundingBox& inner )
        {
            constexpr F32 TOLERANCE = 1e-5f;
            for ( U8 axis = 0u; axis < 3u; ++axis )
            {
                if ( inner._min[axis] < box._min[axis] - TOLERANCE || inner._max[axis] > box._max[axis] + TOLERANCE )
                {
                    return false;
                }
            }
            return true;
        }
    } // namespace

    TEST_CASE( "Frames blend the last two ticks of a live pose", "[animation][live]" )
    {
        LiveFixture fixture{};
        const Pose first  = fixture.turned( 10.f );
        const Pose second = fixture.turned( 50.f );

        fixture.step();
        fixture.show( first );
        CHECK( SamePalette( fixture.draw( 0.5 ), fixture.palette( first ) ) );

        fixture.show( second );
        CHECK( SamePalette( fixture.draw( 0.5 ), fixture.palette( first ) ) );
        fixture.step();
        CHECK( fixture._body.frameTicked() );
        CHECK( SamePalette( fixture.draw( 0.0 ), fixture.palette( first ) ) );
        CHECK( SamePalette( fixture.draw( 0.5 ), fixture.halfway( first, second ) ) );
        const PoseKey halfway = fixture._body.pose();
        CHECK( SamePalette( fixture.draw( 1.0 ), fixture.palette( second ) ) );
        const std::span<const mat4<F32>> hitPalette = Access::RenderedPalette( fixture._body );
        CHECK( SamePalette( Palette( hitPalette.data(), hitPalette.data() + hitPalette.size() ), fixture.palette( second ) ) );
        // Motion vectors compare with what the last frame drew
        CHECK( fixture._body.previousPose() == halfway );
        CHECK( fixture._body.previousSkinPaletteOffset() != SkinPaletteTable::INVALID_OFFSET );

        SECTION( "Without another call the pose comes to rest, and says so once" )
        {
            fixture.step();
            CHECK( fixture._body.frameTicked() );
            CHECK( SamePalette( fixture.draw( 0.25 ), fixture.palette( second ) ) );
            const PoseKey resting = fixture._body.pose();
            CHECK( SamePalette( fixture.draw( 0.75 ), fixture.palette( second ) ) );
            CHECK( fixture._body.pose() == resting );

            fixture.step();
            CHECK_FALSE( fixture._body.frameTicked() );
            fixture.show( second );
            fixture.step();
            CHECK_FALSE( fixture._body.frameTicked() );
        }

        SECTION( "The last call of a tick counts" )
        {
            fixture.show( fixture.turned( 80.f ) );
            fixture.show( first );
            fixture.step();
            CHECK( SamePalette( fixture.draw( 1.0 ), fixture.palette( first ) ) );
            CHECK( SamePalette( fixture.draw( 0.0 ), fixture.palette( second ) ) );
        }
    }

    TEST_CASE( "A live pose hides the clips, which play on", "[animation][live]" )
    {
        LiveFixture fixture{};
        LiveFixture untouched{};

        fixture.show( fixture.turned( 30.f ) );
        for ( U8 i = 0u; i < 10u; ++i )
        {
            fixture.step();
            untouched.step();
        }
        CHECK_FALSE( SamePalette( fixture.draw( 1.0 ), untouched.draw( 1.0 ) ) );

        Access::ClearPose( fixture._body );
        Access::ClearPose( fixture._prop );
        CHECK( SamePalette( fixture.draw( 1.0 ), untouched.draw( 1.0 ) ) );
        fixture.step();
        CHECK( fixture._body.frameTicked() );
    }

    TEST_CASE( "The bounds of a live pose hold every frame between its last two ticks", "[animation][live][bounds]" )
    {
        LiveFixture fixture{};
        Pose from;
        Pose to;

        SECTION( "A swing that reaches farthest away from its middle" )
        {
            from = fixture.turned( -15.f );
            to   = fixture.turned( 45.f );

            BoundingBox sampled = PoseSkinBounds( fixture._bounds, fixture.palette( from ) );
            sampled.add( PoseSkinBounds( fixture._bounds, fixture.palette( to ) ) );
            sampled.add( PoseSkinBounds( fixture._bounds, fixture.halfway( from, to ) ) );
            REQUIRE_FALSE( Holds( sampled, PoseSkinBounds( fixture._bounds, fixture.blended( from, to, 0.25f ) ) ) );
        }
        SECTION( "Wide turns about each axis" )
        {
            const float3 axis = GENERATE( WORLD_X_AXIS, WORLD_Y_AXIS, WORLD_Z_AXIS );
            from = fixture.turned( -70.f, axis );
            to   = fixture.turned( 100.f, axis );
        }
        SECTION( "Joints that turn, move and scale at once" )
        {
            from = fixture.turned( -40.f, WORLD_Z_AXIS );
            to   = fixture.turned( 90.f, WORLD_Z_AXIS );
            for ( size_t joint = 0u; joint < from.size(); ++joint )
            {
                from[joint]._scale = { 0.6f, 1.2f, 0.9f };
                to[joint]._scale   = { 1.3f, 0.7f, 1.1f };
                to[joint]._translation += float3{ 0.1f, -0.2f, 0.3f };
                // The same rotation, on the other side of the quaternion sphere
                to[joint]._rotation = to[joint]._rotation * -1.f;
            }
        }
        SECTION( "Rotations that are not unit quaternions" )
        {
            from = fixture.turned( 30.f );
            for ( JointTransform& transform : from )
            {
                transform._rotation = transform._rotation * 0.98f;
            }
            to = from;
            to.front()._translation.x += 0.01f;
        }

        fixture.show( from );
        fixture.show( to );
        fixture.step();

        BoundingBox box;
        REQUIRE( fixture._body.takePoseBounds( box ) );
        constexpr U32 STEPS = 64u;
        for ( U32 i = 0u; i <= STEPS; ++i )
        {
            CAPTURE( i );
            CHECK( Holds( box, PoseSkinBounds( fixture._bounds, fixture.blended( from, to, to_F32( i ) / STEPS ) ) ) );
        }
        CHECK_FALSE( fixture._body.takePoseBounds( box ) );

        // At rest the box fits the pose
        fixture.step();
        REQUIRE( fixture._body.takePoseBounds( box ) );
        const BoundingBox resting = PoseSkinBounds( fixture._bounds, fixture.blended( to, to, 0.f ) );
        CHECK( Holds( box, resting ) );
        CHECK( Holds( resting, box ) );

        Access::ClearPose( fixture._body );
        REQUIRE( fixture._body.takePoseBounds( box ) );
        CHECK( box == fixture._bounds._clipBounds[0] );
    }

    TEST_CASE( "A small step of a live pose adds little to its bounds", "[animation][live][bounds]" )
    {
        LiveFixture fixture{};
        const Pose from = fixture.turned( 20.f );
        const Pose to   = fixture.turned( 20.5f );
        fixture.show( from );
        fixture.show( to );
        fixture.step();

        BoundingBox both = PoseSkinBounds( fixture._bounds, fixture.palette( from ) );
        both.add( PoseSkinBounds( fixture._bounds, fixture.palette( to ) ) );
        BoundingBox box;
        REQUIRE( fixture._body.takePoseBounds( box ) );
        CHECK( Holds( box, both ) );
        CHECK( (box.getExtent() - both.getExtent()).length() < both.getExtent().length() * 0.01f );
    }

    TEST_CASE( "Parts keep the live pose that any one of them already shows", "[animation][live]" )
    {
        LiveFixture fixture{};
        const Pose first  = fixture.turned( 10.f );
        const Pose second = fixture.turned( 50.f );
        const std::array<AnimationComponent*, 1u> body{ &fixture._body };
        const std::array<AnimationComponent*, 2u> both{ &fixture._prop, &fixture._body };

        REQUIRE( Access::SetPose( body, { first.data(), first.size() } ) );
        fixture.step();
        REQUIRE( Access::SetPose( both, { second.data(), second.size() } ) );
        CHECK( SamePalette( fixture.draw( 1.0 ), fixture.palette( first ) ) );
        fixture.step();
        CHECK( SamePalette( fixture.draw( 0.5 ), fixture.halfway( first, second ) ) );
    }

    TEST_CASE( "A live pose follows turns too small to see", "[animation][live]" )
    {
        LiveFixture fixture{};
        fixture.show( fixture.turned( 10.f ) );
        fixture.step();
        fixture.step();
        REQUIRE_FALSE( fixture._body.frameTicked() );
        fixture.show( fixture.turned( 10.05f ) );
        fixture.step();
        CHECK( fixture._body.frameTicked() );
    }

    TEST_CASE( "A live pose reports in every tick whether it still moves until the next one", "[animation][live][shadows]" )
    {
        LiveFixture fixture{};
        // The flags of the reports in one tick
        const auto reports = [&fixture]()
        {
            fixture.step();
            vector<U32> ret;
            Access::EmitEvents( fixture._body, [&ret]( const ECS::CustomEvent& event )
            {
                if ( event._type == ECS::CustomEvent::Type::AnimationUpdated )
                {
                    ret.push_back( event._flag );
                }
            } );
            return ret;
        };
        const vector<U32> moving{ 1u };
        const vector<U32> resting{ 0u };

        // Also in the first tick of all, which has no pose to compare with
        fixture.show( fixture.turned( 5.f ) );
        fixture.show( fixture.turned( 10.f ) );
        CHECK( reports() == moving );
        DIVIDE_UNUSED( fixture.draw( 0.5 ) );

        // And in the second tick before a frame
        fixture.show( fixture.turned( 20.f ) );
        CHECK( reports() == moving );
        fixture.show( fixture.turned( 30.f ) );
        CHECK( reports() == moving );
        DIVIDE_UNUSED( fixture.draw( 0.5 ) );

        CHECK( reports() == resting );
        DIVIDE_UNUSED( fixture.draw( 0.5 ) );
        CHECK( reports().empty() );
    }

    TEST_CASE( "A live pose needs one transform per joint", "[animation][live]" )
    {
        LiveFixture fixture{};
        Pose pose = fixture.turned( 10.f );
        pose.pop_back();
        CHECK_FALSE( Access::SetPose( fixture._parts, { pose.data(), pose.size() } ) );
        CHECK_FALSE( Access::SetPose( fixture._parts, {} ) );

        fixture.step();
        LiveFixture untouched{};
        untouched.step();
        CHECK( SamePalette( fixture.draw( 1.0 ), untouched.draw( 1.0 ) ) );
    }

} // namespace Divide
