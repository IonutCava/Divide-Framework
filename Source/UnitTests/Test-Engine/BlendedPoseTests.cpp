// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/AnimationComponent.h"
#include "Geometry/Animations/Headers/BlendedPose.h"
#include "Geometry/Animations/Headers/GreyboxCharacter.h"
#include "Geometry/Animations/Headers/PoseEvaluation.h"
#include "Geometry/Animations/Headers/SkinBounds.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "UnitTests/Test-Engine/AnimationTestAccess.h"

namespace Divide
{
    using namespace Animation;
    using Access = Attorney::AnimationSystemTestAccess;

    namespace
    {
        constexpr F32 POSE_TOLERANCE = 1e-3f;

        using Palette = vector<mat4<F32>>;
        using Pose    = vector<JointTransform>;

        struct PlatformScope
        {
            PlatformScope()
            {
                platformInitRunListener::PlatformInit();
            }
        };

        /// A greybox character with two clips and one animation system that can hold any number of its parts
        struct BlendFixture
        {
            explicit BlendFixture( const bool useDualQuaternions = false )
                : _animator( useDualQuaternions )
            {
                GreyboxCharacter character = BuildGreyboxCharacter( {} );
                _positions   = character._positions;
                _boneIndices = character._boneIndices;
                _boneWeights = character._boneWeights;
                Attorney::SceneAnimatorTestAccess::RegisterAnimations( _animator, MOV( character._clips ) );
                REQUIRE( _animator.init( _context, MOV( character._root ) ) );
                REQUIRE( _animator.clips().size() == 2u );

                _previousGlobalState = _system.getAnimationState();
                _system.toggleAnimationState( true );
            }

            ~BlendFixture()
            {
                _system.toggleAnimationState( _previousGlobalState );
            }

            [[nodiscard]] BlendedPose makePose() const
            {
                return BlendedPose{ skeleton(), clips(), _animator.useDualQuaternion() };
            }

            [[nodiscard]] const Skeleton& skeleton() const { return _animator.skeleton(); }
            [[nodiscard]] std::span<const AnimationClip> clips() const { return { _animator.clips().data(), _animator.clips().size() }; }
            [[nodiscard]] const string& clipName( const U32 clip ) const { return _animator.animationName( clip ); }

            [[nodiscard]] Pose sample( const U32 clip, const D64 seconds ) const
            {
                Pose ret( skeleton().jointCount() );
                SampleClip( clips()[clip], seconds, true, ret );
                return ret;
            }

            [[nodiscard]] Palette palette( const Pose& pose ) const
            {
                vector<mat4<F32>> model( skeleton().jointCount() );
                Palette ret( skeleton().paletteSize() );
                LocalToModel( skeleton(), pose, model );
                BuildSkinPalette( skeleton(), model, ret );
                return ret;
            }

            void step( const F32 milliseconds )
            {
                _system.PreUpdate( milliseconds );
                _system.Update( milliseconds );
            }

            // Every member below needs an initialised platform
            PlatformScope _platform{};
            platformInitRunListener::LocalizationScope _localization{};
            Application     _app{};
            PlatformContext _context{ _app };
            ECS::ECSEngine  _engine{};
            AnimationSystem _system{ _engine, _context };
            SceneAnimator   _animator;
            vector<float3>   _positions;
            vector<vec4<U8>> _boneIndices;
            vector<vec4<U8>> _boneWeights;
            bool _previousGlobalState{ true };
        };

        [[nodiscard]] bool SamePalette( const std::span<const mat4<F32>> a, const std::span<const mat4<F32>> b, const F32 tolerance = POSE_TOLERANCE )
        {
            return a.size() == b.size() &&
                   std::equal( a.begin(), a.end(), b.begin(), [tolerance]( const mat4<F32>& x, const mat4<F32>& y )
                   {
                       return x.compare( y, tolerance );
                   } );
        }

        [[nodiscard]] Palette Copy( const std::span<const mat4<F32>> palette )
        {
            return Palette( palette.data(), palette.data() + palette.size() );
        }

        [[nodiscard]] Palette StoredPalette( const SkinPaletteTable& table, const U32 offset, const size_t entryCount )
        {
            Palette ret( entryCount );
            REQUIRE( offset + entryCount * 4u <= table.data().size() );
            std::memcpy( ret.data(), table.data().data() + offset, entryCount * sizeof( mat4<F32> ) );
            return ret;
        }
    } // namespace

    TEST_CASE( "A crossfade moves from the outgoing clip to the incoming one while both play on", "[animation][blend]" )
    {
        const BlendFixture fixture{};
        BlendedPose pose = fixture.makePose();
        CHECK( pose.palette().empty() );
        CHECK_FALSE( pose.active() );

        constexpr D64 OUTGOING_START = 0.3;
        CHECK( pose.crossfadeBase( { ._baseSeconds = OUTGOING_START, ._baseClip = 0u }, 1u, 0.1, 0.4f ) == 0.1 );
        CHECK( pose.active() );
        pose.evaluate();
        CHECK( SamePalette( pose.palette(), fixture.palette( fixture.sample( 0u, OUTGOING_START ) ) ) );
        CHECK_FALSE( SamePalette( pose.palette(), fixture.palette( fixture.sample( 1u, 0.1 ) ) ) );

        // The speed moves clip time, not the fade
        pose.advance( { ._baseSeconds = 0.3, ._deltaSeconds = 0.1, ._speed = 2.f, ._baseClip = 1u } );
        pose.evaluate();
        Pose expected( fixture.skeleton().jointCount() );
        BlendPoses( fixture.sample( 0u, OUTGOING_START + 0.2 ), fixture.sample( 1u, 0.3 ), 0.25f, expected );
        CHECK( SamePalette( pose.palette(), fixture.palette( expected ) ) );

        // A pause holds the fade
        pose.advance( { ._baseSeconds = 0.3, ._baseClip = 1u } );
        pose.evaluate();
        CHECK( SamePalette( pose.palette(), fixture.palette( expected ) ) );

        pose.advance( { ._baseSeconds = 0.6, ._deltaSeconds = 0.31, ._baseClip = 1u } );
        CHECK_FALSE( pose.active() );
        pose.evaluate();
        CHECK( SamePalette( pose.palette(), fixture.palette( fixture.sample( 1u, 0.6 ) ) ) );
    }

    TEST_CASE( "A crossfade can turn around without a jump, and a plain clip change ends it", "[animation][blend]" )
    {
        const BlendFixture fixture{};
        BlendedPose pose = fixture.makePose();

        CHECK( pose.crossfadeBase( { ._baseSeconds = 0.5, ._baseClip = 0u }, 1u, 0.0, 1.f ) == 0.0 );
        pose.advance( { ._baseSeconds = 0.25, ._deltaSeconds = 0.25, ._baseClip = 1u } );
        pose.evaluate();
        const Palette before = Copy( pose.palette() );

        // Clip 0 carries on from where its fade had taken it
        const D64 resumed = pose.crossfadeBase( { ._baseSeconds = 0.25, ._baseClip = 1u }, 0u, 0.0, 1.f );
        CHECK( resumed == Catch::Approx( 0.75 ) );
        pose.evaluate();
        CHECK( SamePalette( pose.palette(), before ) );

        // It only has a quarter of the way to go
        pose.advance( { ._baseSeconds = resumed + 0.26, ._deltaSeconds = 0.26, ._baseClip = 0u } );
        CHECK_FALSE( pose.active() );

        CHECK( pose.crossfadeBase( { ._baseSeconds = 0.0, ._baseClip = 0u }, 1u, 0.0, 1.f ) == 0.0 );
        pose.advance( { ._baseSeconds = 0.0, ._deltaSeconds = 0.1, ._baseClip = 0u } );
        CHECK_FALSE( pose.active() );
    }

    TEST_CASE( "A masked layer replaces only the joints below its root", "[animation][blend]" )
    {
        const BlendFixture fixture{};
        const Skeleton& skeleton = fixture.skeleton();

        vector<F32> mask;
        CHECK_FALSE( MaskFromJoint( skeleton, _ID( "no such joint" ), mask ) );

        // The first joint of the spine that has both an ancestor and a descendant
        const JointIndex head = skeleton.findJoint( _ID( "head" ) );
        REQUIRE( head != INVALID_JOINT );
        const JointIndex maskRoot = skeleton.parents()[head];
        REQUIRE( maskRoot != INVALID_JOINT );
        REQUIRE( MaskFromJoint( skeleton, skeleton.nameHashes()[maskRoot], mask ) );
        CHECK( mask[maskRoot] == 1.f );
        CHECK( mask[head] == 1.f );
        CHECK( mask[0] == 0.f );

        BlendedPose pose = fixture.makePose();
        pose.playLayer( 1u, { ._clip = 1u }, { mask.data(), mask.size() } );
        pose.advance( { ._baseSeconds = 0.4, ._deltaSeconds = 0.2, ._baseClip = 0u } );
        pose.evaluate();

        Pose expected = fixture.sample( 0u, 0.4 );
        const Pose layer = fixture.sample( 1u, 0.2 );
        for ( size_t joint = 0u; joint < expected.size(); ++joint )
        {
            if ( mask[joint] > 0.f )
            {
                expected[joint] = layer[joint];
            }
        }
        CHECK( SamePalette( pose.palette(), fixture.palette( expected ) ) );
        CHECK_FALSE( SamePalette( pose.palette(), fixture.palette( fixture.sample( 0u, 0.4 ) ) ) );

        SECTION( "A higher layer covers it" )
        {
            pose.playLayer( 3u, { ._clip = 0u }, {} );
            pose.advance( { ._baseSeconds = 0.4, ._deltaSeconds = 0.1, ._baseClip = 0u } );
            pose.evaluate();
            CHECK( SamePalette( pose.palette(), fixture.palette( fixture.sample( 0u, 0.1 ) ) ) );
        }
        SECTION( "Stopping it fades back to the clip below" )
        {
            pose.stopLayer( 1u, 0.5f );
            pose.advance( { ._baseSeconds = 0.4, ._deltaSeconds = 0.25, ._baseClip = 0u } );
            CHECK( pose.active() );
            pose.advance( { ._baseSeconds = 0.4, ._deltaSeconds = 0.26, ._baseClip = 0u } );
            CHECK_FALSE( pose.active() );
            pose.evaluate();
            CHECK( SamePalette( pose.palette(), fixture.palette( fixture.sample( 0u, 0.4 ) ) ) );
        }
    }

    TEST_CASE( "Editing speed while paused preserves a one-shot layer's fade", "[animation][blend]" )
    {
        const BlendFixture fixture{};
        BlendedPose pose = fixture.makePose();
        const D64 duration = fixture.clips()[1].duration();
        pose.playLayer( 1u, { ._clip = 1u, ._fadeSeconds = to_F32( duration * 0.25 ), ._loop = false }, {} );
        pose.advance( { ._deltaSeconds = duration * 0.875, ._speed = 1.f, ._baseClip = 0u } );
        pose.evaluate();
        const Palette before = Copy( pose.palette() );
        pose.advance( { ._deltaSeconds = 0.0, ._speed = 2.f, ._baseClip = 0u } );
        pose.evaluate();
        CHECK( SamePalette( pose.palette(), before ) );
    }

    TEST_CASE( "A layer whose clip does not loop fades in, and fades out by its last frame", "[animation][blend]" )
    {
        const BlendFixture fixture{};
        const F32 speed    = GENERATE( 0.5f, 1.f, 4.f );
        const D64 duration = fixture.clips()[1].duration() / speed;
        const F32 fade     = GENERATE( 0.f, 0.25f, 100.f );
        CAPTURE( fade, speed );

        BlendedPose pose = fixture.makePose();
        pose.playLayer( 2u, { ._clip = 1u, ._fadeSeconds = fade, ._loop = false }, {} );

        constexpr D64 STEP = 0.01;
        const Palette base = fixture.palette( fixture.sample( 0u, 0.0 ) );
        bool isFullySeen = false;
        D64 elapsed = 0.0;
        while ( pose.active() && elapsed < duration * 2.0 )
        {
            pose.advance( { ._deltaSeconds = STEP, ._speed = speed, ._baseClip = 0u } );
            elapsed += STEP;
            pose.evaluate();
            isFullySeen = isFullySeen || SamePalette( pose.palette(), fixture.palette( fixture.sample( 1u, elapsed * speed ) ), 0.05f );
        }
        CHECK( isFullySeen );
        CHECK( elapsed == Catch::Approx( duration ).margin( STEP * 2.0 ) );
        CHECK( SamePalette( pose.palette(), base ) );
    }

    TEST_CASE( "Changing a layer's clip, mask or end never makes the pose jump", "[animation][blend]" )
    {
        const BlendFixture fixture{};
        const Skeleton& skeleton = fixture.skeleton();
        vector<F32> mask;
        REQUIRE( MaskFromJoint( skeleton, _ID( "head" ), mask ) );

        const bool startMasked = GENERATE( true, false );
        const std::span<const F32> headOnly{ mask.data(), mask.size() };
        const std::span<const F32> firstMask  = startMasked ? headOnly : std::span<const F32>{};
        const std::span<const F32> secondMask = startMasked ? std::span<const F32>{} : headOnly;

        BlendedPose pose = fixture.makePose();
        pose.playLayer( 1u, { ._clip = 1u, ._loop = false }, firstMask );
        const D64 almostOver = fixture.clips()[1].duration() - 0.1;
        pose.advance( { ._deltaSeconds = almostOver, ._baseClip = 0u } );
        pose.evaluate();
        const Palette before = Copy( pose.palette() );

        SECTION( "A new clip with another mask" )
        {
            pose.playLayer( 1u, { ._clip = 0u, ._fadeSeconds = 0.5f }, secondMask );
            pose.advance( { ._baseClip = 0u } );
            pose.evaluate();
            CHECK( SamePalette( pose.palette(), before ) );
        }
        SECTION( "Stopping for longer than the clip lasts" )
        {
            pose.stopLayer( 1u, 1.f );
            pose.advance( { ._deltaSeconds = 0.2, ._baseClip = 0u } );
            REQUIRE( pose.active() );
            pose.evaluate();
            const Pose base = fixture.sample( 0u, 0.0 );
            const std::span<const JointTransform> last = fixture.clips()[1].sample( fixture.clips()[1].sampleCount() - 1u );
            Pose expected = base;
            for ( size_t joint = 0u; joint < base.size(); ++joint )
            {
                expected[joint] = Interpolate( base[joint], last[joint], firstMask.empty() ? 0.8f : 0.8f * mask[joint] );
            }
            CHECK( SamePalette( pose.palette(), fixture.palette( expected ) ) );
        }
    }

    TEST_CASE( "Asking for a looping layer in every update does not restart it", "[animation][blend]" )
    {
        const BlendFixture fixture{};
        BlendedPose pose = fixture.makePose();

        constexpr U32 UPDATE_COUNT = 40u;
        constexpr D64 STEP = 0.02;
        // Too short to divide by
        const F32 fade = GENERATE( 0.2f, 1e-40f );
        for ( U32 i = 0u; i < UPDATE_COUNT; ++i )
        {
            pose.playLayer( 1u, { ._clip = 1u, ._fadeSeconds = fade }, {} );
            pose.advance( { ._deltaSeconds = STEP, ._baseClip = 0u } );
        }
        pose.evaluate();
        CHECK( SamePalette( pose.palette(), fixture.palette( fixture.sample( 1u, UPDATE_COUNT * STEP ) ) ) );

        // A clip that does not loop starts again, like a repeated attack
        pose.playLayer( 1u, { ._clip = 1u, ._loop = false }, {} );
        pose.advance( { ._baseClip = 0u } );
        pose.evaluate();
        CHECK( SamePalette( pose.palette(), fixture.palette( fixture.sample( 1u, 0.0 ) ) ) );
    }

    TEST_CASE( "Motion vectors compare blended poses with the one that was drawn", "[animation][blend]" )
    {
        const BlendFixture fixture{ GENERATE( false, true ) };
        const size_t valueCount = fixture.skeleton().paletteSize() * (fixture._animator.useDualQuaternion() ? 2u : 4u);

        const auto stored = [valueCount]( const SkinPaletteTable& table, const U32 offset )
        {
            REQUIRE( offset + valueCount <= table.data().size() );
            return vector<float4>( table.data().data() + offset, table.data().data() + offset + valueCount );
        };

        BlendedPose pose = fixture.makePose();
        CHECK( pose.crossfadeBase( { ._baseClip = 0u }, 1u, 0.0, 1.f ) == 0.0 );
        pose.evaluate();

        SkinPaletteTable table;
        table.beginFrame();
        const BlendedPose::Written first = pose.write( table );
        CHECK( first._previous == SkinPaletteTable::INVALID_OFFSET );
        CHECK( first._currentPose.valid() );
        CHECK_FALSE( first._previousPose.valid() );
        const vector<float4> drawn = stored( table, first._current );

        // Two updates before the next frame: the pose in between was never drawn
        for ( const D64 seconds : { 0.1, 0.2 } )
        {
            pose.advance( { ._baseSeconds = seconds, ._deltaSeconds = 0.1, ._baseClip = 1u } );
            pose.evaluate();
        }
        table.beginFrame();
        const BlendedPose::Written second = pose.write( table );
        const BlendedPose::Written again  = pose.write( table );
        CHECK( stored( table, second._previous ) == drawn );
        CHECK_FALSE( stored( table, second._current ) == drawn );
        CHECK( again._current == second._current );
        CHECK( again._previous == second._previous );
        CHECK_FALSE( second._currentPose == first._currentPose );
        CHECK( second._previousPose == first._currentPose );
        CHECK( again._currentPose == second._currentPose );
        CHECK( table.data().size() == valueCount * 2u );

        // Nothing moved
        const vector<float4> held = stored( table, second._current );
        table.beginFrame();
        const BlendedPose::Written third = pose.write( table );
        CHECK( third._current == third._previous );
        CHECK( third._currentPose == second._currentPose );
        CHECK( third._previousPose == second._currentPose );
        CHECK_FALSE( fixture.makePose().write( table )._currentPose == third._currentPose );
        CHECK( stored( table, third._current ) == held );
    }

    TEST_CASE( "A character's parts share one blended pose and return to baked frames", "[animation][blend]" )
    {
        BlendFixture fixture{};
        const size_t entryCount = fixture.skeleton().paletteSize();

        SkinBoundsBuilder builder( fixture.skeleton().inverseBind(), false );
        for ( size_t v = 0u; v < fixture._positions.size(); ++v )
        {
            builder.add( fixture._positions[v], fixture._boneIndices[v], fixture._boneWeights[v] );
        }
        SkinBounds bounds;
        builder.finish( 0.f, {}, bounds );

        AnimationComponent body{ nullptr, fixture._context };
        AnimationComponent prop{ nullptr, fixture._context };
        const std::array<AnimationComponent*, 2u> parts{ &body, &prop };
        for ( AnimationComponent* const part : parts )
        {
            part->setAnimator( &fixture._animator );
            part->setSkinBounds( &bounds );
        }
        Access::SetComponents( fixture._system, { &body, &prop } );

        fixture.step( 100.f );
        SkinPaletteTable table;
        table.beginFrame();
        body.writeSkinPalettes( table );
        prop.writeSkinPalettes( table );
        const Palette lastBaked     = StoredPalette( table, body.skinPaletteOffset(), entryCount );
        const PoseKey lastBakedPose = body.pose();
        CHECK( lastBakedPose.valid() );

        CHECK_FALSE( Access::Crossfade( parts, "no such clip", 0.2f ) );
        CHECK_FALSE( Access::Crossfade( parts, fixture.clipName( 0u ), 0.2f ) );
        REQUIRE( Access::Crossfade( parts, fixture.clipName( 1u ), 0.2f ) );
        CHECK( body.animationIndex() == 1u );
        CHECK( prop.animationIndex() == 1u );
        // The walk over the parts has already reached both, so neither replays the clip on the other
        const std::optional<ECS::CustomEvent> change = Access::TakeChange( body );
        REQUIRE( change.has_value() );
        CHECK( change->_dataPair._first == 0u );

        // Drawn before any update: still the outgoing clip
        table.beginFrame();
        body.writeSkinPalettes( table );
        prop.writeSkinPalettes( table );
        CHECK( body.skinPaletteOffset() == prop.skinPaletteOffset() );
        CHECK( SamePalette( StoredPalette( table, body.skinPaletteOffset(), entryCount ), fixture.palette( fixture.sample( 0u, 0.1 ) ) ) );
        CHECK( SamePalette( StoredPalette( table, body.previousSkinPaletteOffset(), entryCount ), lastBaked ) );
        CHECK_FALSE( body.pose() == lastBakedPose );
        CHECK( body.pose() == prop.pose() );
        CHECK( body.previousPose() == lastBakedPose );

        fixture.step( 100.f );
        CHECK( body.frameTicked() );
        Pose half( fixture.skeleton().jointCount() );
        BlendPoses( fixture.sample( 0u, 0.2 ), fixture.sample( 1u, 0.1 ), 0.5f, half );
        const Palette halfPalette = fixture.palette( half );
        table.beginFrame();
        body.writeSkinPalettes( table );
        prop.writeSkinPalettes( table );
        CHECK( body.skinPaletteOffset() == prop.skinPaletteOffset() );
        CHECK( SamePalette( StoredPalette( table, body.skinPaletteOffset(), entryCount ), halfPalette ) );
        const PoseKey halfPose = body.pose();
        CHECK( body.skeletonLines().size() + 1u == fixture.skeleton().jointCount() );

        BoundingBox posed;
        REQUIRE( body.takePoseBounds( posed ) );
        BoundingBox unchanged;
        CHECK_FALSE( body.takePoseBounds( unchanged ) );
        const BoundingBox expected = PoseSkinBounds( bounds, { halfPalette.data(), halfPalette.size() } );
        CHECK( posed._min.compare( expected._min, POSE_TOLERANCE ) );
        CHECK( posed._max.compare( expected._max, POSE_TOLERANCE ) );

        fixture.step( 110.f );
        table.beginFrame();
        for ( AnimationComponent* const part : parts )
        {
            part->writeSkinPalettes( table );
            const BoneMatrices& baked = fixture._animator.transformMatrices( 1u, part->renderedFrameIndex() );
            CHECK( SamePalette( StoredPalette( table, part->skinPaletteOffset(), entryCount ), { baked.data(), entryCount } ) );
            CHECK( SamePalette( StoredPalette( table, part->previousSkinPaletteOffset(), entryCount ), halfPalette ) );
            CHECK( part->previousPose() == halfPose );
            CHECK( part->pose()._source == lastBakedPose._source );
        }

        SECTION( "Layers go through the same parts" )
        {
            CHECK_FALSE( Access::PlayLayer( parts, 1u, fixture.clipName( 0u ), { ._joint = "no such joint" } ) );
            REQUIRE( Access::PlayLayer( parts, 1u, fixture.clipName( 0u ), {} ) );
            fixture.step( 50.f );
            table.beginFrame();
            body.writeSkinPalettes( table );
            CHECK( SamePalette( StoredPalette( table, body.skinPaletteOffset(), entryCount ), fixture.palette( fixture.sample( 0u, 0.05 ) ) ) );

            Access::StopLayer( parts, 1u, 0.f );
            fixture.step( 50.f );
            table.beginFrame();
            body.writeSkinPalettes( table );
            const BoneMatrices& baked = fixture._animator.transformMatrices( 1u, body.renderedFrameIndex() );
            CHECK( SamePalette( StoredPalette( table, body.skinPaletteOffset(), entryCount ), { baked.data(), entryCount } ) );
        }
    }

    TEST_CASE( "Asking parts for a layer that already plays builds nothing", "[animation][blend]" )
    {
        BlendFixture fixture{};
        AnimationComponent body{ nullptr, fixture._context };
        AnimationComponent prop{ nullptr, fixture._context };
        body.setAnimator( &fixture._animator );
        prop.setAnimator( &fixture._animator );
        const std::array<AnimationComponent*, 2u> parts{ &body, &prop };
        Access::SetComponents( fixture._system, { &body, &prop } );

        const AnimationComponent::LayerSettings settings{ ._joint = "head", ._fadeSeconds = 0.2f };
        REQUIRE( Access::PlayLayer( parts, 1u, fixture.clipName( 1u ), settings ) );
        fixture.step( 50.f );
        const U64 revision = Access::BlendRevision( body );
        REQUIRE( revision != 0u );

        CHECK( Access::PlayLayer( parts, 1u, fixture.clipName( 1u ), settings ) );
        CHECK( Access::BlendRevision( body ) == revision );

        // Anything else about the request has to go through
        CHECK( Access::PlayLayer( parts, 1u, fixture.clipName( 1u ), { ._fadeSeconds = 0.2f } ) );
        CHECK( Access::BlendRevision( body ) != revision );
        const U64 changedRevision = Access::BlendRevision( body );
        Access::StopLayer( parts, 1u, 0.2f );
        CHECK( Access::PlayLayer( parts, 1u, fixture.clipName( 1u ), { ._fadeSeconds = 0.2f } ) );
        CHECK( Access::BlendRevision( body ) != changedRevision );
    }

    TEST_CASE( "Blending parts on different clips keep following the same part", "[animation][blend]" )
    {
        BlendFixture fixture{};
        const Skeleton& skeleton = fixture.skeleton();
        const size_t entryCount  = skeleton.paletteSize();
        vector<F32> mask;
        REQUIRE( MaskFromJoint( skeleton, _ID( "head" ), mask ) );

        const auto expected = [&fixture, &mask]( const U32 baseClip, const D64 seconds )
        {
            Pose ret         = fixture.sample( baseClip, seconds );
            const Pose layer = fixture.sample( 0u, seconds );
            for ( size_t joint = 0u; joint < ret.size(); ++joint )
            {
                ret[joint] = mask[joint] > 0.f ? layer[joint] : ret[joint];
            }
            return fixture.palette( ret );
        };
        SkinPaletteTable table;
        const auto drawn = [entryCount, &table]( AnimationComponent& part )
        {
            table.beginFrame();
            part.writeSkinPalettes( table );
            return StoredPalette( table, part.skinPaletteOffset(), entryCount );
        };

        const bool suspended = GENERATE( false, true );
        CAPTURE( suspended );
        AnimationComponent prop{ nullptr, fixture._context };
        prop.setAnimator( &fixture._animator );
        std::optional<AnimationComponent> leader{ std::in_place, nullptr, fixture._context };
        {
            AnimationComponent& body = *leader;
            body.setAnimator( &fixture._animator );
            REQUIRE( body.playAnimation( 1u ) );
            const std::array<AnimationComponent*, 2u> parts{ &body, &prop };
            // The system visits the parts in another order than the scene graph
            Access::SetComponents( fixture._system, { &prop, &body } );

            REQUIRE( Access::PlayLayer( parts, 1u, fixture.clipName( 0u ), { ._joint = "head" } ) );
            CHECK( SamePalette( drawn( prop ), expected( 1u, 0.0 ) ) );
            fixture.step( 100.f );
            CHECK( SamePalette( drawn( prop ), expected( 1u, 0.1 ) ) );
        }

        // A removed part can stay alive until the editor restores the scene.
        if ( suspended )
        {
            leader->onSimulationRemoved();
        }
        else
        {
            leader.reset();
        }
        Access::SetComponents( fixture._system, { &prop } );
        fixture.step( 100.f );
        CHECK( SamePalette( drawn( prop ), expected( 0u, 0.2 ) ) );
    }

} // namespace Divide
