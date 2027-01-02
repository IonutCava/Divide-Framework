// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/AnimationComponent.h"
#include "Geometry/Animations/Headers/AnimationUtils.h"
#include "Geometry/Animations/Headers/GreyboxCharacter.h"
#include "Geometry/Animations/Headers/JointBounds.h"
#include "Geometry/Animations/Headers/PoseEvaluation.h"
#include "Geometry/Animations/Headers/SkinBounds.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Graphs/Headers/SceneNodeFwd.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "UnitTests/Test-Engine/AnimationTestAccess.h"
#include "Utility/Headers/XMLNode.h"

#include <assimp/anim.h>
#include <numbers>

namespace Divide
{
    using namespace Animation;

    namespace
    {
        constexpr F32 MATRIX_TOLERANCE = 1e-3f;

        [[nodiscard]] mat4<F32> GlobalTransform( const Bone& bone )
        {
            return bone.parent() != nullptr ? bone._localTransform * GlobalTransform( *bone.parent() ) : bone._localTransform;
        }

        void CollectBakedPalette( const Bone& bone, vector<mat4<F32>>& paletteOut )
        {
            if ( bone._boneID != Bone::INVALID_BONE_IDX )
            {
                paletteOut[bone._boneID] = bone._offsetMatrix * GlobalTransform( bone );
            }
            for ( const Bone_uptr& child : bone.children() )
            {
                CollectBakedPalette( *child, paletteOut );
            }
        }

        /// The palette the old SceneAnimator bake produces for one time
        void BakedPalette( Bone& root, AnimEvaluator& clip, const D64 timeSeconds, vector<mat4<F32>>& paletteOut )
        {
            clip.evaluate( timeSeconds, root );
            CollectBakedPalette( root, paletteOut );
        }

        void CpuPalette( const Skeleton& skeleton, const AnimationClip& clip, const D64 timeSeconds, vector<JointTransform>& local, vector<mat4<F32>>& model, vector<mat4<F32>>& paletteOut )
        {
            SampleClip( clip, timeSeconds, true, local );
            LocalToModel( skeleton, local, model );
            BuildSkinPalette( skeleton, model, paletteOut );
        }

        [[nodiscard]] vector<U64> AnimatedNames( const GreyboxCharacter& character )
        {
            vector<U64> ret;
            for ( const auto& clip : character._clips )
            {
                for ( const AnimationChannel& channel : clip->channels() )
                {
                    ret.push_back( channel._nameKey );
                }
            }
            return ret;
        }

        [[nodiscard]] Skeleton BuildGreyboxSkeleton( const GreyboxCharacter& character )
        {
            Skeleton ret;
            SkeletonBuildStats stats;
            REQUIRE( BuildSkeleton( *character._root, AnimatedNames( character ), ret, stats ) );
            return ret;
        }

        [[nodiscard]] float3 SkinVertex( const GreyboxCharacter& character, const size_t vertex, const vector<mat4<F32>>& palette )
        {
            float3 ret{ 0.f };
            for ( U8 i = 0u; i < 4u; ++i )
            {
                const U8 weight = character._boneWeights[vertex][i];
                if ( weight > 0u )
                {
                    ret += palette[character._boneIndices[vertex][i]] * character._positions[vertex] * (weight / 255.f);
                }
            }
            return ret;
        }

        [[nodiscard]] bool ContainsWithTolerance( const BoundingBox& box, const float3& point, const F32 tolerance = 1e-4f )
        {
            return point.x >= box._min.x - tolerance && point.y >= box._min.y - tolerance && point.z >= box._min.z - tolerance &&
                   point.x <= box._max.x + tolerance && point.y <= box._max.y + tolerance && point.z <= box._max.z + tolerance;
        }

        [[nodiscard]] bool SameRotation( const quatf& a, const quatf& b, const F32 tolerance = 1e-4f )
        {
            return std::abs( std::abs( NormalizedRotation( a ).dot( NormalizedRotation( b ) ) ) - 1.f ) <= tolerance;
        }
    } // namespace

    TEST_CASE( "Flat skeleton is parent-first, prunes unused nodes and maps the palette", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const GreyboxCharacter character = BuildGreyboxCharacter( {} );
        Skeleton skeleton;
        SkeletonBuildStats stats;
        REQUIRE( BuildSkeleton( *character._root, AnimatedNames( character ), skeleton, stats ) );

        // The unskinned scene root is kept as an ancestor; the helper leaf is dropped.
        CHECK( stats._sourceNodeCount == character._skinnedJointCount + 2u );
        CHECK( skeleton.jointCount() == character._skinnedJointCount + 1u );
        CHECK( skeleton.findJoint( _ID( "head_helper" ) ) == INVALID_JOINT );
        CHECK( skeleton.findJoint( _ID( "head" ) ) != INVALID_JOINT );
        CHECK( stats._shearedJointCount == 0u );

        CHECK( skeleton.parents()[0] == INVALID_JOINT );
        for ( size_t j = 1u; j < skeleton.jointCount(); ++j )
        {
            CHECK( skeleton.parents()[j] < j );
        }

        REQUIRE( skeleton.paletteSize() == character._skinnedJointCount );
        for ( size_t p = 0u; p < skeleton.paletteSize(); ++p )
        {
            const JointIndex joint = skeleton.paletteJoints()[p];
            REQUIRE( joint != INVALID_JOINT );
            const Bone* bone = character._root->find( skeleton.nameHashes()[joint] );
            REQUIRE( bone != nullptr );
            CHECK( bone->_boneID == p );
            CHECK( skeleton.inverseBind()[p].compare( bone->_offsetMatrix, MATRIX_TOLERANCE ) );
        }

        // The bind pose reproduces the bind skinning palette, which is the identity.
        vector<mat4<F32>> model( skeleton.jointCount() );
        vector<mat4<F32>> palette( skeleton.paletteSize() );
        LocalToModel( skeleton, skeleton.bindPose(), model );
        BuildSkinPalette( skeleton, model, palette );
        for ( const mat4<F32>& entry : palette )
        {
            CHECK( entry.compare( MAT4_IDENTITY, MATRIX_TOLERANCE ) );
        }
    }

    TEST_CASE( "Joint matrices round trip and match the import path", "[animation]" )
    {
        const JointTransform transforms[]
        {
            { quatf{}, float3( 0.f ), float3( 1.f ) },
            { NormalizedRotation( quatf( 0.2f, -0.4f, 0.1f, 0.85f ) ), float3( 1.f, -2.f, 3.f ), float3( 0.5f, 2.f, 1.5f ) },
            { NormalizedRotation( quatf( -0.6f, 0.3f, 0.5f, 0.2f ) ), float3( -0.25f, 0.f, 4.f ), float3( -1.f, 1.f, 1.f ) },
        };

        for ( const JointTransform& transform : transforms )
        {
            const mat4<F32> matrix = ToMatrix( transform );

            // Built the way AnimEvaluator::evaluate builds a joint matrix: rotation, scaled columns, translation.
            const aiQuaternion rotation( transform._rotation.W(), transform._rotation.X(), transform._rotation.Y(), transform._rotation.Z() );
            aiMatrix4x4 assimpMatrix( rotation.GetMatrix() );
            assimpMatrix.a1 *= transform._scale.x; assimpMatrix.b1 *= transform._scale.x; assimpMatrix.c1 *= transform._scale.x;
            assimpMatrix.a2 *= transform._scale.y; assimpMatrix.b2 *= transform._scale.y; assimpMatrix.c2 *= transform._scale.y;
            assimpMatrix.a3 *= transform._scale.z; assimpMatrix.b3 *= transform._scale.z; assimpMatrix.c3 *= transform._scale.z;
            assimpMatrix.a4 = transform._translation.x;
            assimpMatrix.b4 = transform._translation.y;
            assimpMatrix.c4 = transform._translation.z;
            mat4<F32> imported;
            AnimUtils::TransformMatrix( assimpMatrix, imported );
            CHECK( matrix.compare( imported, MATRIX_TOLERANCE ) );

            JointTransform decomposed;
            CHECK( DecomposeJointMatrix( matrix, decomposed ) );
            CHECK( ToMatrix( decomposed ).compare( matrix, MATRIX_TOLERANCE ) );
        }

        mat4<F32> sheared = MAT4_IDENTITY;
        sheared.m[1][0] = 0.5f;
        JointTransform decomposed;
        CHECK_FALSE( DecomposeJointMatrix( sheared, decomposed ) );
    }

    TEST_CASE( "Reflected transforms share one form so equal poses blend without collapsing", "[animation]" )
    {
        platformInitRunListener::PlatformInit();

        quatf rotation;
        rotation.fromAxisAngle( float3( 0.f, 0.6f, 0.8f ), Angle::RADIANS_F{ 0.6f } );
        rotation = NormalizedRotation( rotation );

        for ( const float3 scale : { float3( 1.f, -1.f, 1.f ), float3( 1.5f, 1.f, -0.5f ), float3( -1.f, -1.f, 1.f ), float3( -2.f, -1.f, -1.f ) } )
        {
            INFO( "scale " << scale.x << " " << scale.y << " " << scale.z );
            JointTransform authored;
            authored._rotation = rotation;
            authored._translation = float3( 1.f, 2.f, 3.f );
            authored._scale = scale;
            const mat4<F32> matrix = ToMatrix( authored );

            JointTransform keyed = authored;
            CanonicalizeReflection( keyed );
            CHECK( ToMatrix( keyed ).compare( matrix, MATRIX_TOLERANCE ) );
            CHECK( keyed._scale.y > 0.f );
            CHECK( keyed._scale.z > 0.f );

            JointTransform decomposed;
            REQUIRE( DecomposeJointMatrix( matrix, decomposed ) );
            const JointTransform halfway = Interpolate( keyed, decomposed, 0.5f );
            CHECK( ToMatrix( halfway ).compare( matrix, MATRIX_TOLERANCE ) );
        }
    }

    TEST_CASE( "Clip sample rate follows the key grid", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        CHECK( ChooseSampleRate( 0.f ) == Config::Animation::MIN_SAMPLE_RATE_HZ );
        CHECK( ChooseSampleRate( 24.f ) == 48.f );
        CHECK( ChooseSampleRate( 30.f ) == 30.f );
        CHECK( ChooseSampleRate( 10.f ) == 30.f );
        CHECK( ChooseSampleRate( 60.f ) == 60.f );
        CHECK( ChooseSampleRate( 100.f ) == 50.f );
        CHECK( ChooseSampleRate( 120.f ) == 60.f );
        CHECK( ChooseSampleRate( 60.005f ) == Config::Animation::MAX_SAMPLE_RATE_HZ );
        CHECK( ChooseSampleRate( 29.999f ) == Config::Animation::MIN_SAMPLE_RATE_HZ );
        CHECK( SampleCountFor( 1.0, ChooseSampleRate( 60.005f ) ) == 61u );

        CHECK( SampleCountFor( 2.0, 30.f ) == 61u );
        CHECK( SampleCountFor( 0.0, 30.f ) == 2u );
        CHECK( SampleCountFor( 0.01, 30.f ) == 2u );

        GreyboxCharacterDescriptor descriptor{};
        descriptor._keyRateHz = 24.f;
        descriptor._clipCount = 1u;
        const GreyboxCharacter character = BuildGreyboxCharacter( descriptor );
        CHECK( DetectKeyGridRate( *character._clips.front() ) == 24.f );

        const Skeleton skeleton = BuildGreyboxSkeleton( character );
        AnimationClip clip;
        REQUIRE( BuildClip( skeleton, *character._clips.front(), clip ) );
        CHECK( clip.sampleRate() == 48.f );
        CHECK( clip.sampleCount() == 97u );
        CHECK( clip.duration() == descriptor._clipDurationSeconds );
    }

    TEST_CASE( "Built clips keep their duration and tick rate", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        GreyboxCharacterDescriptor descriptor{};
        descriptor._clipCount = 1u;
        descriptor._clipDurationSeconds = 1.02f;
        descriptor._keyRateHz = 24.f;
        const GreyboxCharacter character = BuildGreyboxCharacter( descriptor );
        REQUIRE( character._clips.size() == 1u );
        const AnimEvaluator& clip = *character._clips.front();
        REQUIRE( !clip.channels().empty() );
        const vector<aiQuatKey>& rotationKeys = clip.channels().front()._rotationKeys;
        REQUIRE( rotationKeys.size() == 26u );
        CHECK( rotationKeys[24].mTime == 24.0 );
        CHECK( rotationKeys.back().mTime == to_D64( descriptor._clipDurationSeconds ) * to_D64( descriptor._keyRateHz ) );
        CHECK( clip.duration() == rotationKeys.back().mTime );
        CHECK( DetectKeyGridRate( clip ) == descriptor._keyRateHz );

        const Skeleton skeleton = BuildGreyboxSkeleton( character );
        AnimationClip sampledClip;
        REQUIRE( BuildClip( skeleton, clip, sampledClip ) );
        CHECK( sampledClip.sampleRate() == 48.f );
        CHECK( sampledClip.duration() == descriptor._clipDurationSeconds );

        // Sub-epsilon Assimp rates must not fall back to ANIMATION_TICKS_PER_SECOND.
        descriptor._clipDurationSeconds = 2.f;
        descriptor._keyRateHz = 1e-16f;
        const GreyboxCharacter tinyRateCharacter = BuildGreyboxCharacter( descriptor );
        REQUIRE( tinyRateCharacter._clips.size() == 1u );
        CHECK( tinyRateCharacter._clips.front()->ticksPerSecond() == to_D64( descriptor._keyRateHz ) );
        AnimationClip tinyRateClip;
        REQUIRE( BuildClip( BuildGreyboxSkeleton( tinyRateCharacter ), *tinyRateCharacter._clips.front(), tinyRateClip ) );
        CHECK( tinyRateClip.duration() == Catch::Approx( descriptor._clipDurationSeconds ) );
    }

    TEST_CASE( "A duration between grid points keeps samples on the key grid", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        // 24 ticks per second with keys at ticks 0, 1 and 2, but a declared duration of 2.25 ticks
        aiAnimation animation;
        animation.mName = aiString( "off_grid_duration" );
        animation.mTicksPerSecond = 24.0;
        animation.mDuration = 2.25;
        animation.mNumChannels = 1u;
        animation.mChannels = new aiNodeAnim*[1];
        aiNodeAnim* channel = new aiNodeAnim();
        animation.mChannels[0] = channel;
        channel->mNodeName = aiString( "joint" );
        channel->mNumPositionKeys = 3u;
        channel->mPositionKeys = new aiVectorKey[3]
        {
            aiVectorKey( 0.0, aiVector3D( 0.f, 0.f, 0.f ) ),
            aiVectorKey( 1.0, aiVector3D( 1.f, 0.f, 0.f ) ),
            aiVectorKey( 2.0, aiVector3D( 0.f, 0.f, 0.f ) )
        };
        channel->mNumRotationKeys = 1u;
        channel->mRotationKeys = new aiQuatKey[1]{ aiQuatKey( 0.0, aiQuaternion() ) };
        const AnimEvaluator source( &animation, 0u );

        const Bone_uptr root = std::make_unique<Bone>( "joint", nullptr );
        root->_boneID = 0u;
        const U64 animatedNames[] = { _ID( "joint" ) };
        Skeleton skeleton;
        SkeletonBuildStats stats;
        REQUIRE( BuildSkeleton( *root, animatedNames, skeleton, stats ) );

        AnimationClip clip;
        REQUIRE( BuildClip( skeleton, source, clip ) );
        CHECK( clip.sampleRate() == 48.f );
        // Samples at ticks 0, 0.5, 1, 1.5 and 2, then a short last span to 2.25
        REQUIRE( clip.sampleCount() == 6u );
        CHECK( std::abs( SampleTime( clip, 2u ) - 1.0 / 24.0 ) <= 1e-9 );
        CHECK( std::abs( SampleTime( clip, 5u ) - 2.25 / 24.0 ) <= 1e-9 );

        vector<JointTransform> pose( 1u );
        SampleClip( clip, 1.0 / 24.0, false, pose );
        CHECK( std::abs( pose[0]._translation.x - 1.f ) <= 1e-5f );
        SampleClip( clip, 2.0 / 24.0, false, pose );
        CHECK( std::abs( pose[0]._translation.x ) <= 1e-5f );
    }

    TEST_CASE( "Clip samples equal the channel keys at key times", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const GreyboxCharacter character = BuildGreyboxCharacter( {} );
        const Skeleton skeleton = BuildGreyboxSkeleton( character );
        const AnimEvaluator& source = *character._clips.front();

        AnimationClip clip;
        REQUIRE( BuildClip( skeleton, source, clip ) );
        REQUIRE( clip.sampleCount() == source.channels().front()._rotationKeys.size() );
        CHECK( clip.byteSize() == clip.sampleCount() * skeleton.jointCount() * sizeof( JointTransform ) );

        for ( const AnimationChannel& channel : source.channels() )
        {
            const JointIndex joint = skeleton.findJoint( channel._nameKey );
            REQUIRE( joint != INVALID_JOINT );
            for ( U32 s = 0u; s < clip.sampleCount(); ++s )
            {
                const JointTransform& sample = clip.sample( s )[joint];
                const aiQuaternion& key = channel._rotationKeys[s].mValue;
                INFO( "joint " << joint << " sample " << s << " key t " << channel._rotationKeys[s].mTime << " q " << key.x << "," << key.y << "," << key.z << "," << key.w
                      << " got " << sample._rotation.X() << "," << sample._rotation.Y() << "," << sample._rotation.Z() << "," << sample._rotation.W() );
                CHECK( SameRotation( sample._rotation, quatf( key.x, key.y, key.z, key.w ) ) );
                const aiVector3D& position = channel._positionKeys[channel._positionKeys.size() > 1u ? s : 0u].mValue;
                CHECK( sample._translation.compare( float3( position.x, position.y, position.z ), 1e-5f ) );
            }
        }

        // The scene root has no channel and holds its bind pose.
        for ( U32 s = 0u; s < clip.sampleCount(); ++s )
        {
            CHECK( ToMatrix( clip.sample( s )[0] ).compare( ToMatrix( skeleton.bindPose()[0] ), MATRIX_TOLERANCE ) );
        }
    }

    TEST_CASE( "CPU palette matches the baked evaluator", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        for ( const bool animateScale : { false, true } )
        {
            GreyboxCharacterDescriptor descriptor{};
            descriptor._animateScale = animateScale;
            descriptor._clipCount = 3u;
            GreyboxCharacter character = BuildGreyboxCharacter( descriptor );
            const Skeleton skeleton = BuildGreyboxSkeleton( character );

            vector<JointTransform> local( skeleton.jointCount() );
            vector<mat4<F32>> model( skeleton.jointCount() );
            vector<mat4<F32>> cpu( skeleton.paletteSize() );
            vector<mat4<F32>> baked( skeleton.paletteSize() );

            for ( const auto& source : character._clips )
            {
                AnimationClip clip;
                REQUIRE( BuildClip( skeleton, *source, clip ) );
                CHECK( clip.hasScale() == animateScale );

                // The old evaluator steps scale, so a time that rounds to just below a key picks the previous key.
                // Sampling just past each key keeps both evaluators on the same key.
                constexpr D64 PAST_KEY_SECONDS = 1e-6;
                const D64 step = clip.duration() / (clip.sampleCount() - 1u);
                for ( U32 s = 0u; s + 1u < clip.sampleCount(); ++s )
                {
                    INFO( "clip " << clip.name().c_str() << " sample " << s << " scale " << animateScale );
                    CpuPalette( skeleton, clip, s * step + PAST_KEY_SECONDS, local, model, cpu );
                    BakedPalette( *character._root, *source, s * step + PAST_KEY_SECONDS, baked );
                    for ( size_t p = 0u; p < cpu.size(); ++p )
                    {
                        CHECK( cpu[p].compare( baked[p], MATRIX_TOLERANCE ) );
                    }

                    // The old evaluator steps scale between keys, so only compare between samples without scale.
                    if ( !animateScale )
                    {
                        CpuPalette( skeleton, clip, (s + 0.5) * step, local, model, cpu );
                        BakedPalette( *character._root, *source, (s + 0.5) * step, baked );
                        for ( size_t p = 0u; p < cpu.size(); ++p )
                        {
                            CHECK( cpu[p].compare( baked[p], 1e-2f ) );
                        }
                    }
                }
            }
        }
    }

    TEST_CASE( "Baking a clip does not depend on the clips baked before it", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        GreyboxCharacterDescriptor descriptor{};
        descriptor._partialClips = true;

        GreyboxCharacter afterFullClip = BuildGreyboxCharacter( descriptor );
        GreyboxCharacter alone = BuildGreyboxCharacter( descriptor );
        REQUIRE( afterFullClip._clips.size() == 2u );
        REQUIRE( alone._clips[1]->channels().size() < alone._clips[0]->channels().size() );

        SceneAnimator bothClips{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( bothClips, MOV( afterFullClip._clips ) );
        REQUIRE( bothClips.init( context, MOV( afterFullClip._root ) ) );

        vector<std::unique_ptr<AnimEvaluator>> partialOnly;
        partialOnly.emplace_back( MOV( alone._clips[1] ) );
        SceneAnimator partialClip{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( partialClip, MOV( partialOnly ) );
        REQUIRE( partialClip.init( context, MOV( alone._root ) ) );

        REQUIRE( bothClips.frameCount( 1u ) == partialClip.frameCount( 0u ) );
        for ( U32 frame = 0u; frame < partialClip.frameCount( 0u ); ++frame )
        {
            const BoneMatrices& baked = bothClips.transformMatrices( 1u, frame );
            const BoneMatrices& expected = partialClip.transformMatrices( 0u, frame );
            REQUIRE( baked.size() == expected.size() );
            for ( size_t bone = 0u; bone < baked.size(); ++bone )
            {
                INFO( "frame " << frame << " bone " << bone );
                CHECK( baked[bone].compare( expected[bone], MATRIX_TOLERANCE ) );
            }
        }

        // Skeleton lines are built lazily from the shared bone tree; the full clip's pose must not leak into the partial clip's lines
        const U32 lastFrame = partialClip.frameCount( 0u ) - 1u;
        const vector<Line> fullClipLines = bothClips.skeletonLines( 0u, bothClips.frameCount( 0u ) / 2u );
        REQUIRE_FALSE( fullClipLines.empty() );
        const vector<Line> lines = bothClips.skeletonLines( 1u, lastFrame );
        const vector<Line> expectedLines = partialClip.skeletonLines( 0u, lastFrame );
        REQUIRE_FALSE( lines.empty() );
        REQUIRE( lines.size() == expectedLines.size() );
        for ( size_t i = 0u; i < lines.size(); ++i )
        {
            INFO( "line " << i );
            CHECK( lines[i]._positionStart.compare( expectedLines[i]._positionStart, 1e-3f ) );
            CHECK( lines[i]._positionEnd.compare( expectedLines[i]._positionEnd, 1e-3f ) );
        }
    }

    TEST_CASE( "Sampling wraps looping clips and clamps the others", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const GreyboxCharacter character = BuildGreyboxCharacter( {} );
        const Skeleton skeleton = BuildGreyboxSkeleton( character );
        AnimationClip clip;
        REQUIRE( BuildClip( skeleton, *character._clips.front(), clip ) );

        vector<JointTransform> a( skeleton.jointCount() );
        vector<JointTransform> b( skeleton.jointCount() );
        const D64 time = 0.37;

        SampleClip( clip, time, true, a );
        SampleClip( clip, time + clip.duration() * 3.0, true, b );
        for ( size_t j = 0u; j < a.size(); ++j )
        {
            CHECK( ToMatrix( a[j] ).compare( ToMatrix( b[j] ), MATRIX_TOLERANCE ) );
        }

        SampleClip( clip, time - clip.duration(), true, b );
        for ( size_t j = 0u; j < a.size(); ++j )
        {
            CHECK( ToMatrix( a[j] ).compare( ToMatrix( b[j] ), MATRIX_TOLERANCE ) );
        }

        SampleClip( clip, clip.duration() * 5.0, false, b );
        const std::span<const JointTransform> last = clip.sample( clip.sampleCount() - 1u );
        for ( size_t j = 0u; j < a.size(); ++j )
        {
            CHECK( ToMatrix( last[j] ).compare( ToMatrix( b[j] ), MATRIX_TOLERANCE ) );
        }
    }

    TEST_CASE( "Pose blending hits its endpoints and takes the shorter arc", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        GreyboxCharacterDescriptor descriptor{};
        descriptor._clipCount = 2u;
        const GreyboxCharacter character = BuildGreyboxCharacter( descriptor );
        const Skeleton skeleton = BuildGreyboxSkeleton( character );
        AnimationClip clipA, clipB;
        REQUIRE( BuildClip( skeleton, *character._clips[0], clipA ) );
        REQUIRE( BuildClip( skeleton, *character._clips[1], clipB ) );

        const size_t jointCount = skeleton.jointCount();
        vector<JointTransform> a( jointCount ), b( jointCount ), blended( jointCount );
        SampleClip( clipA, 0.5, true, a );
        SampleClip( clipB, 1.25, true, b );

        BlendPoses( a, b, 0.f, blended );
        for ( size_t j = 0u; j < jointCount; ++j )
        {
            CHECK( ToMatrix( blended[j] ).compare( ToMatrix( a[j] ), MATRIX_TOLERANCE ) );
        }

        BlendPoses( a, b, 1.f, blended );
        for ( size_t j = 0u; j < jointCount; ++j )
        {
            CHECK( ToMatrix( blended[j] ).compare( ToMatrix( b[j] ), MATRIX_TOLERANCE ) );
        }

        vector<F32> weights( jointCount );
        for ( size_t j = 0u; j < jointCount; ++j )
        {
            weights[j] = j % 2u == 0u ? 0.f : 1.f;
        }
        BlendPoses( a, b, weights, blended );
        for ( size_t j = 0u; j < jointCount; ++j )
        {
            CHECK( ToMatrix( blended[j] ).compare( ToMatrix( j % 2u == 0u ? a[j] : b[j] ), MATRIX_TOLERANCE ) );
        }

        // q and -q are the same rotation, so halfway between them is that rotation too.
        JointTransform positive{};
        positive._rotation = NormalizedRotation( quatf( 0.3f, 0.1f, -0.2f, 0.9f ) );
        JointTransform negative = positive;
        negative._rotation = positive._rotation * -1.f;
        CHECK( SameRotation( Interpolate( positive, negative, 0.5f )._rotation, positive._rotation ) );
    }

    TEST_CASE( "Live stages can edit a joint and convert model transforms back", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const GreyboxCharacter character = BuildGreyboxCharacter( {} );
        const Skeleton skeleton = BuildGreyboxSkeleton( character );
        AnimationClip clip;
        REQUIRE( BuildClip( skeleton, *character._clips.front(), clip ) );

        const size_t jointCount = skeleton.jointCount();
        vector<JointTransform> local( jointCount ), recovered( jointCount );
        vector<mat4<F32>> model( jointCount ), full( jointCount );
        SampleClip( clip, 0.8, true, local );
        LocalToModel( skeleton, local, model );

        REQUIRE( ModelToLocal( skeleton, model, recovered ) );
        for ( size_t j = 0u; j < jointCount; ++j )
        {
            CHECK( ToMatrix( recovered[j] ).compare( ToMatrix( local[j] ), MATRIX_TOLERANCE ) );
        }

        const JointIndex head = skeleton.findJoint( _ID( "head" ) );
        const JointIndex edited = skeleton.parents()[head];
        local[edited]._rotation = NormalizedRotation( quatf( 0.f, 0.38f, 0.f, 0.92f ) );
        LocalToModel( skeleton, local, model, edited );
        LocalToModel( skeleton, local, full );
        for ( size_t j = 0u; j < jointCount; ++j )
        {
            CHECK( model[j].compare( full[j], MATRIX_TOLERANCE ) );
        }
    }

    TEST_CASE( "Joint bounds hold their vertices in every pose", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        GreyboxCharacterDescriptor descriptor{};
        descriptor._animateScale = true;
        const GreyboxCharacter character = BuildGreyboxCharacter( descriptor );
        const Skeleton skeleton = BuildGreyboxSkeleton( character );

        JointBoundsBuilder builder( skeleton.inverseBind() );
        for ( size_t v = 0u; v < character._positions.size(); ++v )
        {
            builder.add( character._positions[v], character._boneIndices[v], character._boneWeights[v] );
        }
        builder.add( float3( 100.f ), vec4<U8>( U8_ZERO ), vec4<U8>( U8_ZERO ) );

        JointBounds bounds;
        builder.finish( bounds );
        CHECK( bounds._unweightedVertexCount == 1u );
        CHECK( bounds.hitVolumeCount() == skeleton.paletteSize() );
        REQUIRE( bounds._cull.size() == skeleton.paletteSize() );

        for ( size_t v = 0u; v < character._positions.size(); ++v )
        {
            const vec4<U8>& indices = character._boneIndices[v];
            const vec4<U8>& weights = character._boneWeights[v];
            const U8 dominant = weights[1] > weights[0] ? indices[1] : indices[0];
            CHECK( ContainsWithTolerance( bounds._hit[dominant], skeleton.inverseBind()[dominant] * character._positions[v] ) );
        }

        vector<JointTransform> local( skeleton.jointCount() );
        vector<mat4<F32>> model( skeleton.jointCount() );
        vector<mat4<F32>> palette( skeleton.paletteSize() );
        for ( const auto& source : character._clips )
        {
            AnimationClip clip;
            REQUIRE( BuildClip( skeleton, *source, clip ) );
            for ( U32 s = 0u; s < clip.sampleCount(); ++s )
            {
                const std::span<const JointTransform> pose = clip.sample( s );
                LocalToModel( skeleton, pose, model );
                BuildSkinPalette( skeleton, model, palette );

                BoundingBox posed;
                PoseBounds( skeleton, bounds, model, posed );
                for ( size_t v = 0u; v < character._positions.size(); ++v )
                {
                    INFO( "sample " << s << " vertex " << v );
                    CHECK( ContainsWithTolerance( posed, SkinVertex( character, v, palette ) ) );
                }
            }
        }
    }

    TEST_CASE( "Dual-quaternion skinning blends rotations and translations like the shader", "[animation]" )
    {
        platformInitRunListener::PlatformInit();

        const auto toPalette = []( const std::array<mat4<F32>, 2>& matrices )
        {
            std::array<DualQuaternion, 2> ret{};
            for ( size_t i = 0u; i < ret.size(); ++i )
            {
                REQUIRE( Util::ToDualQuaternion( matrices[i], ret[i].a, ret[i].b ) );
            }
            return ret;
        };

        const float3 position{ 1.f, 0.f, 0.f };
        const vec4<U8> indices{ to_U8( 0u ), to_U8( 1u ), U8_ZERO, U8_ZERO };
        const vec4<U8> evenWeights{ to_U8( 128u ), to_U8( 127u ), U8_ZERO, U8_ZERO };
        const vec4<U8> secondOnly{ U8_ZERO, to_U8( 255u ), U8_ZERO, U8_ZERO };

        JointTransform turned{};
        turned._rotation = quatf( 0.f, 0.f, std::sqrt( 0.5f ), std::sqrt( 0.5f ) );
        const std::array<mat4<F32>, 2> turn{ MAT4_IDENTITY, ToMatrix( turned ) };
        std::array<DualQuaternion, 2> palette = toPalette( turn );

        // Half of a quarter turn stays on the circle, where a blended matrix would cut the corner
        const float3 halfTurn = SkinPosition( position, indices, evenWeights, palette );
        CHECK( halfTurn.length() == Catch::Approx( 1.f ).margin( 1e-3f ) );
        CHECK( halfTurn.x == Catch::Approx( std::sqrt( 0.5f ) ).margin( 5e-3f ) );
        CHECK( std::abs( halfTurn.y ) == Catch::Approx( std::sqrt( 0.5f ) ).margin( 5e-3f ) );
        CHECK( SkinPosition( position, indices, secondOnly, palette ).compare( turn[1] * position, 1e-3f ) );
        CHECK( DualQuaternionOvershoot( position, indices, secondOnly, turn, palette ) < 1e-3f );

        // Both signs of a quaternion are the same rotation
        palette[1].a = palette[1].a * -1.f;
        palette[1].b = palette[1].b * -1.f;
        CHECK( SkinPosition( position, indices, evenWeights, palette ).compare( halfTurn, 1e-3f ) );

        JointTransform moved{};
        moved._translation = { 2.f, 4.f, 6.f };
        const std::array<mat4<F32>, 2> move{ MAT4_IDENTITY, ToMatrix( moved ) };
        const float3 halfMove = SkinPosition( position, indices, evenWeights, toPalette( move ) );
        CHECK( halfMove.x == Catch::Approx( 2.f ).margin( 2e-2f ) );
        CHECK( halfMove.y == Catch::Approx( 2.f ).margin( 2e-2f ) );
        CHECK( halfMove.z == Catch::Approx( 3.f ).margin( 2e-2f ) );
    }

    TEST_CASE( "Posed skin bounds hold every vertex in every baked frame", "[animation][bounds]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const bool useDualQuaternions = GENERATE( false, true );
        CAPTURE( useDualQuaternions );

        Application app;
        PlatformContext context{ app };

        GreyboxCharacterDescriptor descriptor{};
        descriptor._animateScale = true;
        GreyboxCharacter character = BuildGreyboxCharacter( descriptor );

        SceneAnimator animator{ useDualQuaternions };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );

        const size_t vertexCount = character._positions.size();
        F32 padding = 0.f;
        SkinBoundsBuilder builder( animator.skeleton().inverseBind() );
        for ( size_t v = 0u; v < vertexCount; ++v )
        {
            builder.add( character._positions[v], character._boneIndices[v], character._boneWeights[v] );
            for ( size_t clip = 0u; useDualQuaternions && clip < animator.animations().size(); ++clip )
            {
                const AnimEvaluator& evaluator = animator.animationByIndex( to_U32( clip ) );
                for ( U32 frame = 0u; frame < evaluator.frameCount(); ++frame )
                {
                    const BoneMatrices& matrices       = evaluator.transformMatrices( frame );
                    const BoneQuaternions& quaternions = evaluator.transQuaternions()[frame];
                    padding = std::max( padding, DualQuaternionOvershoot( character._positions[v],
                                                                          character._boneIndices[v],
                                                                          character._boneWeights[v],
                                                                          { matrices.data(), matrices.size() },
                                                                          { quaternions.data(), quaternions.size() } ) );
                }
            }
        }

        SkinBounds bounds;
        builder.finish( padding, {}, bounds );
        REQUIRE_FALSE( bounds.empty() );
        CHECK( (padding > 0.f) == useDualQuaternions );

        size_t escaped = 0u;
        for ( size_t clip = 0u; clip < animator.animations().size(); ++clip )
        {
            const AnimEvaluator& evaluator = animator.animationByIndex( to_U32( clip ) );
            for ( U32 frame = 0u; frame < evaluator.frameCount(); ++frame )
            {
                const BoneMatrices& matrices = evaluator.transformMatrices( frame );
                const BoundingBox posed = PoseSkinBounds( bounds, { matrices.data(), matrices.size() } );
                for ( size_t v = 0u; v < vertexCount; ++v )
                {
                    float3 skinned = SkinVertex( character, v, matrices );
                    if ( useDualQuaternions )
                    {
                        const BoneQuaternions& quaternions = evaluator.transQuaternions()[frame];
                        skinned = SkinPosition( character._positions[v],
                                                character._boneIndices[v],
                                                character._boneWeights[v],
                                                { quaternions.data(), quaternions.size() } );
                    }
                    escaped += ContainsWithTolerance( posed, skinned ) ? 0u : 1u;
                }
            }
        }
        CHECK( escaped == 0u );
    }

    TEST_CASE( "Skin bounds keep vertices that no joint moves", "[animation][bounds]" )
    {
        platformInitRunListener::PlatformInit();

        const std::array<mat4<F32>, 1> inverseBind{ MAT4_IDENTITY };
        const vec4<U8> noInfluence{ U8_ZERO };
        const vec4<U8> fullWeight{ to_U8( 255u ), U8_ZERO, U8_ZERO, U8_ZERO };

        SkinBoundsBuilder builder( inverseBind );
        builder.add( float3{ 5.f, 5.f, 5.f }, noInfluence, fullWeight );
        builder.add( float3{ -3.f, 0.f, 0.f }, noInfluence, noInfluence );
        SkinBounds bounds;
        builder.finish( 0.f, {}, bounds );

        const BoundingBox posed = PoseSkinBounds( bounds, inverseBind );
        CHECK( posed._min == float3{ -3.f, 0.f, 0.f } );
        CHECK( posed._max == float3{ 5.f, 5.f, 5.f } );
    }

    TEST_CASE( "Clip bounds include a rotation extremum before the middle of a sample interval", "[animation][bounds]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        aiAnimation animation;
        animation.mName = aiString( "swing" );
        animation.mTicksPerSecond = 60.0;
        animation.mDuration = 2.0;
        animation.mNumChannels = 1u;
        animation.mChannels = new aiNodeAnim*[1];
        auto* channel = new aiNodeAnim();
        animation.mChannels[0] = channel;
        channel->mNodeName = aiString( "joint" );
        const aiVector3D axis{ 0.f, 0.f, 1.f };
        const aiQuaternion from{ axis, -std::numbers::pi_v<F32> / 12.f };
        const aiQuaternion to{ axis, std::numbers::pi_v<F32> / 4.f };
        channel->mNumRotationKeys = 3u;
        channel->mRotationKeys = new aiQuatKey[3]{ aiQuatKey( 0.0, from ), aiQuatKey( 1.0, to ), aiQuatKey( 2.0, from ) };

        const Bone_uptr root = std::make_unique<Bone>( "joint", nullptr );
        root->_boneID = 0u;
        const U64 animatedNames[] = { _ID( "joint" ) };
        Skeleton skeleton;
        SkeletonBuildStats stats;
        REQUIRE( BuildSkeleton( *root, animatedNames, skeleton, stats ) );
        AnimationClip clip;
        REQUIRE( BuildClip( skeleton, AnimEvaluator( &animation, 0u ), clip ) );
        REQUIRE( clip.sampleCount() == 3u );

        SkinBoundsBuilder builder( skeleton.inverseBind() );
        builder.add( float3{ 1.f, 0.f, 0.f }, vec4<U8>{ U8_ZERO }, vec4<U8>{ to_U8( 255u ), U8_ZERO, U8_ZERO, U8_ZERO } );
        SkinBounds bounds;
        builder.finish( 0.f, {}, bounds );
        // The joint swings from -15 to +45 degrees. The vertex reaches x = 1 as the joint passes zero.
        const BoundingBox box = ClipSkinBounds( bounds, skeleton, clip );
        CHECK( box._max.x >= 1.f - 1e-5f );
    }

    TEST_CASE( "Clip and blend bounds hold every pose that can be drawn", "[animation][bounds]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        GreyboxCharacterDescriptor descriptor{};
        descriptor._animateScale = GENERATE( false, true );
        CAPTURE( descriptor._animateScale );
        const GreyboxCharacter character = BuildGreyboxCharacter( descriptor );
        const Skeleton skeleton          = BuildGreyboxSkeleton( character );
        vector<AnimationClip> clips( character._clips.size() );
        REQUIRE( clips.size() == 2u );
        for ( size_t i = 0u; i < clips.size(); ++i )
        {
            REQUIRE( BuildClip( skeleton, *character._clips[i], clips[i] ) );
        }

        SkinBoundsBuilder builder( skeleton.inverseBind() );
        for ( size_t v = 0u; v < character._positions.size(); ++v )
        {
            builder.add( character._positions[v], character._boneIndices[v], character._boneWeights[v] );
        }
        SkinBounds bounds;
        builder.finish( 0.f, {}, bounds );
        const std::array<BoundingBox, 2> clipBounds{ ClipSkinBounds( bounds, skeleton, clips[0] ), ClipSkinBounds( bounds, skeleton, clips[1] ) };
        const BoundingBox blendBounds = BlendSkinBounds( bounds, skeleton, { clips.data(), clips.size() } );
        CHECK_FALSE( clipBounds[0] == clipBounds[1] );

        PoseEvaluator evaluator;
        const auto posed = [&]( const PoseLayer& layer )
        {
            evaluator.evaluate( skeleton, { &layer, 1u } );
            return PoseSkinBounds( bounds, evaluator.palette() );
        };
        const auto holds = []( const BoundingBox& outer, const BoundingBox& inner )
        {
            return ContainsWithTolerance( outer, inner._min ) && ContainsWithTolerance( outer, inner._max );
        };

        // Steps that do not line up with the samples or their midpoints
        constexpr D64 STEP = 0.0137;
        bool clipsHold = true;
        bool blendsHold = true;
        F32 weight = 0.f;
        for ( D64 time = 0.0; time < clips[0].duration(); time += STEP )
        {
            weight = std::fmod( weight + 0.37f, 1.f );
            const PoseSource first{ ._clip = &clips[0], ._cursor = LocateTime( clips[0], time, true ), ._weight = 1.f };
            const PoseSource second{ ._clip = &clips[1], ._cursor = LocateTime( clips[1], time * 1.7, true ), ._weight = 1.f };
            clipsHold = clipsHold && holds( clipBounds[0], posed( { ._current = first } ) ) && holds( clipBounds[1], posed( { ._current = second } ) );

            PoseLayer blend{ ._current = first, ._previous = second };
            blend._current._weight  = weight;
            blend._previous._weight = (1.f - weight) * 0.8f;
            blendsHold = blendsHold && holds( blendBounds, posed( blend ) );
        }
        CHECK( clipsHold );
        CHECK( blendsHold );
        CHECK( holds( blendBounds, clipBounds[0] ) );
        CHECK( holds( blendBounds, posed( {} ) ) );
    }

    TEST_CASE( "Instances of one submesh keep the bounds of their own clip", "[animation][bounds]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        GreyboxCharacter character = BuildGreyboxCharacter( {} );
        SceneAnimator animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );
        REQUIRE( animator.animations().size() == 2u );

        SkinBoundsBuilder builder( animator.skeleton().inverseBind() );
        for ( size_t v = 0u; v < character._positions.size(); ++v )
        {
            builder.add( character._positions[v], character._boneIndices[v], character._boneWeights[v] );
        }
        SkinBounds bounds;
        builder.finish( 0.f, {}, bounds );

        AnimationComponent first{ nullptr, context };
        AnimationComponent second{ nullptr, context };
        first.setAnimator( &animator );
        second.setAnimator( &animator );
        BoundingBox firstBounds, secondBounds;
        CHECK_FALSE( first.takePoseBounds( firstBounds ) );

        first.setSkinBounds( &bounds );
        second.setSkinBounds( &bounds );
        // Nothing has measured the clips yet
        CHECK_FALSE( first.takePoseBounds( firstBounds ) );
        for ( const AnimationClip& clip : animator.clips() )
        {
            bounds._clipBounds.push_back( ClipSkinBounds( bounds, animator.skeleton(), clip ) );
        }

        REQUIRE( second.playAnimation( 1u ) );
        REQUIRE( first.takePoseBounds( firstBounds ) );
        REQUIRE( second.takePoseBounds( secondBounds ) );
        CHECK( firstBounds == bounds._clipBounds[0] );
        CHECK( secondBounds == bounds._clipBounds[1] );

        // One box covers the whole clip
        first.resetTimers( 400.0 );
        CHECK_FALSE( first.takePoseBounds( firstBounds ) );
        first.resetPoseBounds();
        CHECK( first.takePoseBounds( firstBounds ) );

        REQUIRE( second.playAnimation( 0u ) );
        REQUIRE( second.takePoseBounds( secondBounds ) );
        CHECK( secondBounds == bounds._clipBounds[0] );
    }

    TEST_CASE( "Rays hit the volumes of the rendered pose and report joint and tag", "[animation][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        GreyboxCharacter character = BuildGreyboxCharacter( {} );
        SceneAnimator animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );

        const Skeleton& skeleton = animator.skeleton();
        vector<U64> tags( skeleton.paletteSize() );
        for ( size_t p = 0u; p < tags.size(); ++p )
        {
            tags[p] = p + 1u;
        }

        SkinBoundsBuilder builder( skeleton.inverseBind() );
        for ( size_t v = 0u; v < character._positions.size(); ++v )
        {
            builder.add( character._positions[v], character._boneIndices[v], character._boneWeights[v] );
        }
        SkinBounds bounds;
        builder.finish( 0.f, { tags.data(), tags.size() }, bounds );
        REQUIRE( bounds.hasHitVolumes() );

        AnimationComponent component{ nullptr, context };
        component.setAnimator( &animator );
        CHECK_FALSE( component.hasHitVolumes() );
        component.setSkinBounds( &bounds );
        REQUIRE( component.hasHitVolumes() );

        // A scaled, turned and moved character: distances must still come back in world units
        JointTransform placement{};
        placement._rotation    = NormalizedRotation( quatf( 0.f, 0.6f, 0.f, 0.8f ) );
        placement._translation = { 10.f, 1.f, -4.f };
        placement._scale       = float3{ 0.01f };
        const mat4<F32> world  = ToMatrix( placement );

        const auto checkHits = [&]( const std::span<const mat4<F32>> palette )
        {
            for ( const SkinBounds::Entry& entry : bounds._entries )
            {
                // Start inside the volume, so that this joint is hit whatever overlaps it
                const mat4<F32> toWorld = entry._bind * palette[entry._paletteIndex] * world;
                Ray ray{};
                ray._origin    = float4{ toWorld * entry._hitBox.getCenter(), 1.f };
                ray._direction = float4{ 0.f, 1.f, 0.f, 0.f };

                SGNRayResult hit{};
                INFO( "palette " << entry._paletteIndex );
                REQUIRE( component.intersectHitVolumes( GetIntersectionRay( ray ), world, { 0.f, 100.f }, hit ) );
                CHECK( hit.inside );
                CHECK( hit.dist == Catch::Approx( 0.f ).margin( 1e-4f ) );
                REQUIRE( hit.hitTag != 0u );
                CHECK( hit.joint == skeleton.paletteJoints()[hit.hitTag - 1u] );
            }

            const BoundingBox posed = PoseSkinBounds( bounds, palette );
            const float3 top{ posed.getCenter().x, posed._max.y, posed.getCenter().z };

            // The topmost volume, seen from two world units above the character
            const JointIndex head = skeleton.findJoint( _ID( "head" ) );
            size_t headEntry = 0u;
            while ( skeleton.paletteJoints()[bounds._entries[headEntry]._paletteIndex] != head )
            {
                ++headEntry;
            }
            const SkinBounds::Entry& entry = bounds._entries[headEntry];
            Ray down{};
            down._origin    = float4{ (entry._bind * palette[entry._paletteIndex] * world) * entry._hitBox.getCenter(), 1.f };
            down._origin.y  = (world * top).y + 2.f;
            down._direction = float4{ 0.f, -1.f, 0.f, 0.f };
            SGNRayResult hit{};
            REQUIRE( component.intersectHitVolumes( GetIntersectionRay( down ), world, { 0.f, 100.f }, hit ) );
            CHECK( hit.joint == head );
            CHECK_FALSE( hit.inside );
            CHECK( hit.dist >= 2.f - 1e-3f );
            CHECK( hit.dist < (down._origin.y - (world * posed._min).y) );
            CHECK_FALSE( component.intersectHitVolumes( GetIntersectionRay( down ), world, { 0.f, 1.f }, hit ) );

            down._origin.x += 50.f;
            CHECK_FALSE( component.intersectHitVolumes( GetIntersectionRay( down ), world, { 0.f, 100.f }, hit ) );
        };

        PoseEvaluator evaluator;
        for ( const D64 seconds : { 0.0, 0.31 } )
        {
            CAPTURE( seconds );
            component.resetTimers( seconds * 1000.0 );
            const AnimationClip& clip = animator.clips()[0];
            const PoseLayer layer{ ._current = { ._clip = &clip, ._cursor = LocateTime( clip, seconds, true ), ._weight = 1.f } };
            evaluator.evaluate( skeleton, { &layer, 1u } );
            checkHits( evaluator.palette() );
        }

        // The rays follow the held pose even though the playback clock is elsewhere.
        component.holdAnimationAt( 0.f );
        const BoneMatrices& held = animator.transformMatrices( 0u, component.renderedFrameIndex() );
        checkHits( { held.data(), held.size() } );
    }

    TEST_CASE( "Hit volume tags resolve through the bone table", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const GreyboxCharacter character = BuildGreyboxCharacter( {} );
        const Skeleton skeleton = BuildGreyboxSkeleton( character );

        JointBounds bounds;
        JointBoundsBuilder builder( skeleton.inverseBind() );
        for ( size_t v = 0u; v < character._positions.size(); ++v )
        {
            builder.add( character._positions[v], character._boneIndices[v], character._boneWeights[v] );
        }
        builder.finish( bounds );
        REQUIRE( bounds._hitTags.size() == skeleton.paletteSize() );

        // A joint that influences vertices but is never their largest influence has an empty hit box
        const JointIndex weakJoint = skeleton.findJoint( _ID( "arm_l_1" ) );
        REQUIRE( weakJoint != INVALID_JOINT );
        for ( size_t p = 0u; p < skeleton.paletteSize(); ++p )
        {
            if ( skeleton.paletteJoints()[p] == weakJoint )
            {
                bounds._hit[p].reset();
            }
        }

        HitVolumeTable table;
        table._defaultTag = "body";
        table._entries.push_back( { "head", "head" } );
        table._entries.push_back( { "arm_l_0", "" } );
        table._entries.push_back( { "not_a_bone", "head" } );
        table._entries.push_back( { "head_helper", "head" } );
        table._entries.push_back( { "greybox_scene", "body" } );
        table._entries.push_back( { "arm_l_1", "limb" } );

        const HitVolumeTagReport report = ResolveHitVolumeTags( skeleton, table, bounds );
        // The pruned helper is reported like a missing bone; the importer tells the two apart through the Bone tree.
        REQUIRE( report._unknownBones.size() == 2u );
        CHECK( report._unknownBones[0] == "not_a_bone" );
        CHECK( report._unknownBones[1] == "head_helper" );
        REQUIRE( report._bonesWithoutHitVolume.size() == 2u );
        CHECK( report._bonesWithoutHitVolume[0] == "greybox_scene" );
        CHECK( report._bonesWithoutHitVolume[1] == "arm_l_1" );

        for ( size_t p = 0u; p < skeleton.paletteSize(); ++p )
        {
            const string& name = skeleton.names()[skeleton.paletteJoints()[p]];
            const U64 expected = name == "head" ? _ID( "head" ) : name == "arm_l_0" ? 0u : name == "arm_l_1" ? _ID( "limb" ) : _ID( "body" );
            CHECK( bounds._hitTags[p] == expected );
        }

        table._defaultTag.clear();
        const HitVolumeTagReport reportAgain = ResolveHitVolumeTags( skeleton, table, bounds );
        CHECK( reportAgain._unknownBones.size() == 2u );
        for ( size_t p = 0u; p < skeleton.paletteSize(); ++p )
        {
            const string& name = skeleton.names()[skeleton.paletteJoints()[p]];
            CHECK( bounds._hitTags[p] == (name == "head" ? _ID( "head" ) : name == "arm_l_1" ? _ID( "limb" ) : 0u) );
        }
    }

    TEST_CASE( "Hit volume tables read from import settings", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        SECTION( "Default tag, entries, case-insensitive names and nameless entries" )
        {
            XML::Document document{ XML::KeyCase::INSENSITIVE };
            REQUIRE( document.parse( "<import version=\"1\">"
                                         "<HitVolumes Default=\"body\">"
                                             "<bone name=\"head\" tag=\"head\"/>"
                                             "<BONE NAME=\"spine_1\"/>"
                                             "<bone tag=\"limb\"/>"
                                             "<bone name=\"\" tag=\"limb\"/>"
                                             "<socket name=\"hand_l\" tag=\"limb\"/>"
                                             "<bone name=\"arm_l_0\" tag=\"limb\"/>"
                                         "</HitVolumes>"
                                     "</import>", XML::Whitespace::TRIM, "hitVolumes" ) );

            HitVolumeTable table;
            table._entries.push_back( { "stale", "stale" } );
            const U32 namelessEntries = ReadHitVolumeTable( document.root().child( "import" ), table );

            CHECK( namelessEntries == 2u );
            CHECK( table._defaultTag == "body" );
            REQUIRE( table._entries.size() == 3u );
            CHECK( table._entries[0]._bone == "head" );
            CHECK( table._entries[0]._tag == "head" );
            CHECK( table._entries[1]._bone == "spine_1" );
            CHECK( table._entries[1]._tag.empty() );
            CHECK( table._entries[2]._bone == "arm_l_0" );
            CHECK( table._entries[2]._tag == "limb" );
        }

        SECTION( "Settings without hitVolumes clear the table" )
        {
            XML::Document document{ XML::KeyCase::INSENSITIVE };
            REQUIRE( document.parse( "<import version=\"1\"><scale>1</scale></import>", XML::Whitespace::TRIM, "noHitVolumes" ) );

            HitVolumeTable table;
            table._defaultTag = "stale";
            table._entries.push_back( { "stale", "stale" } );
            CHECK( ReadHitVolumeTable( document.root().child( "import" ), table ) == 0u );
            CHECK( table._defaultTag.empty() );
            CHECK( table._entries.empty() );
        }
    }

    TEST_CASE( "Packed bone weights sum to 255 and keep unused influences at zero", "[animation]" )
    {
        const auto sum = []( const vec4<U8>& packed )
        {
            return to_U32( packed[0] ) + packed[1] + packed[2] + packed[3];
        };

        const vec4<U8> quarters = VertexBuffer::PackBoneWeights( FColour4( 0.5f, 0.25f, 0.25f, 0.f ) );
        CHECK( sum( quarters ) == 255u );
        CHECK( quarters[3] == 0u );
        CHECK( quarters[0] >= 127u );

        const vec4<U8> thirds = VertexBuffer::PackBoneWeights( FColour4( 1.f, 1.f, 1.f, 0.f ) );
        CHECK( sum( thirds ) == 255u );
        CHECK( thirds[0] == 85u );
        CHECK( thirds[3] == 0u );

        // Influences cut to four no longer sum to one; packing renormalizes them.
        const vec4<U8> truncated = VertexBuffer::PackBoneWeights( FColour4( 0.3f, 0.3f, 0.2f, 0.1f ) );
        CHECK( sum( truncated ) == 255u );

        const vec4<U8> single = VertexBuffer::PackBoneWeights( FColour4( 1.f, 0.f, 0.f, 0.f ) );
        CHECK( single == vec4<U8>( U8_MAX, U8_ZERO, U8_ZERO, U8_ZERO ) );

        const vec4<U8> none = VertexBuffer::PackBoneWeights( FColour4( 0.f, 0.f, 0.f, 0.f ) );
        CHECK( sum( none ) == 0u );
    }

    TEST_CASE( "A channel without scale keys keeps unit scale over a scaled bind pose", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        GreyboxCharacterDescriptor descriptor{};
        descriptor._clipCount = 1u;
        GreyboxCharacter character = BuildGreyboxCharacter( descriptor );

        // The greybox's unit scale keys are dropped on import, so this joint's channel has no scale track.
        Bone* spine = character._root->find( _ID( "spine_0" ) );
        REQUIRE( spine != nullptr );
        JointTransform scaledBind;
        REQUIRE( DecomposeJointMatrix( spine->_localTransform, scaledBind ) );
        scaledBind._scale = float3( 2.f );
        spine->_localTransform = ToMatrix( scaledBind );

        const Skeleton skeleton = BuildGreyboxSkeleton( character );
        const JointIndex joint = skeleton.findJoint( _ID( "spine_0" ) );
        REQUIRE( joint != INVALID_JOINT );
        CHECK( skeleton.bindPose()[joint]._scale.compare( float3( 2.f ), 1e-4f ) );

        AnimationClip clip;
        REQUIRE( BuildClip( skeleton, *character._clips.front(), clip ) );
        CHECK_FALSE( clip.hasScale() );

        vector<JointTransform> local( skeleton.jointCount() );
        vector<mat4<F32>> model( skeleton.jointCount() );
        vector<mat4<F32>> cpu( skeleton.paletteSize() );
        vector<mat4<F32>> baked( skeleton.paletteSize() );
        for ( U32 s = 0u; s < clip.sampleCount(); s += 7u )
        {
            CHECK( clip.sample( s )[joint]._scale.compare( float3( 1.f ), 1e-5f ) );

            const D64 time = clip.duration() * s / (clip.sampleCount() - 1u) + 1e-6;
            CpuPalette( skeleton, clip, time, local, model, cpu );
            BakedPalette( *character._root, *character._clips.front(), time, baked );
            for ( size_t p = 0u; p < cpu.size(); ++p )
            {
                CHECK( cpu[p].compare( baked[p], MATRIX_TOLERANCE ) );
            }
        }
    }

    TEST_CASE( "Skeleton lines and baked frames sample the same clip time", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        // A parent whose scale steps from 1 to 2 at tick 8, on the frame grid, over a translated child
        Bone_uptr root = std::make_unique<Bone>( "step_scene", nullptr );
        Bone* parent = new Bone( "step_parent", root.get() );
        parent->_boneID = 0u;
        Bone* child = new Bone( "step_child", parent );
        child->_boneID = 1u;
        child->_localTransform = ToMatrix( { quatf{}, float3( 0.f, 1.f, 0.f ), float3( 1.f ) } );
        child->_offsetMatrix = child->_localTransform.getInverse();
        const mat4<F32> childBindGlobal = child->_localTransform;

        aiAnimation animation;
        animation.mName = aiString( "step_scale" );
        animation.mTicksPerSecond = ANIMATION_TICKS_PER_SECOND;
        animation.mDuration = 20.0;
        animation.mNumChannels = 1u;
        animation.mChannels = new aiNodeAnim*[1]{};
        aiNodeAnim* channel = new aiNodeAnim();
        animation.mChannels[0] = channel;
        channel->mNodeName = aiString( "step_parent" );
        channel->mNumRotationKeys = 1u;
        channel->mRotationKeys = new aiQuatKey[1]{ aiQuatKey( 0.0, aiQuaternion() ) };
        channel->mNumPositionKeys = 1u;
        channel->mPositionKeys = new aiVectorKey[1]{ aiVectorKey( 0.0, aiVector3D( 0.f, 0.f, 0.f ) ) };
        channel->mNumScalingKeys = 3u;
        channel->mScalingKeys = new aiVectorKey[3]{ aiVectorKey( 0.0, aiVector3D( 1.f ) ), aiVectorKey( 8.0, aiVector3D( 2.f ) ), aiVectorKey( 20.0, aiVector3D( 1.f ) ) };

        vector<std::unique_ptr<AnimEvaluator>> clips;
        clips.emplace_back( std::make_unique<AnimEvaluator>( &animation, 0u ) );

        SceneAnimator animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( clips ) );
        REQUIRE( animator.init( context, MOV( root ) ) );

        for ( U32 frame = 0u; frame < animator.frameCount( 0u ); ++frame )
        {
            INFO( "frame " << frame );
            const float3 bakedChild = (childBindGlobal * animator.transformMatrices( 0u, frame )[1]).getRow( 3 ).xyz;
            const vector<Line>& lines = animator.skeletonLines( 0u, frame );
            REQUIRE_FALSE( lines.empty() );
            CHECK( lines.back()._positionEnd.compare( bakedChild, 1e-4f ) );
        }
    }

    TEST_CASE( "A freshly initialised animator sizes skeleton lines to every clip frame", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        GreyboxCharacterDescriptor descriptor{};
        descriptor._partialClips = true;
        GreyboxCharacter character = BuildGreyboxCharacter( descriptor );

        SceneAnimator animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );
        REQUIRE( animator.animations().size() == 2u );

        U32 longestClip = 0u;
        for ( U32 clip = 0u; clip < animator.animations().size(); ++clip )
        {
            const AnimEvaluator& evaluator = animator.animationByIndex( clip );
            REQUIRE( evaluator.frameCount() > 0u );
            longestClip = std::max( longestClip, evaluator.frameCount() );

            for ( U32 frame = 0u; frame < evaluator.frameCount(); ++frame )
            {
                INFO( "clip " << clip << " frame " << frame );
                CHECK_FALSE( animator.skeletonLines( clip, frame ).empty() );
            }
            CHECK( animator.skeletonLines( clip, evaluator.frameCount() ).empty() );
        }
        CHECK( animator.getMaxAnimationFrames() == longestClip );

        // Consecutive frames get their own pose, so the first two frames do not share lines
        const vector<Line> frame0 = animator.skeletonLines( 0u, 0u );
        const vector<Line> frame1 = animator.skeletonLines( 0u, 1u );
        REQUIRE( frame0.size() == frame1.size() );
        bool moved = false;
        for ( size_t i = 0u; i < frame0.size(); ++i )
        {
            moved = moved || !frame0[i]._positionEnd.compare( frame1[i]._positionEnd, 1e-4f );
        }
        CHECK( moved );
    }

    TEST_CASE( "Skin palettes follow the selected clip, even while paused", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };

        GreyboxCharacterDescriptor descriptor{};
        descriptor._partialClips = true;
        GreyboxCharacter character = BuildGreyboxCharacter( descriptor );

        SceneAnimator animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );

        AnimationComponent component{ nullptr, context };
        component.setAnimator( &animator );
        component.playAnimations( false );

        const auto expected = [&animator]( const U32 clipIndex, const D64 seconds )
        {
            const AnimationClip& clip = animator.clips()[clipIndex];
            const PoseLayer layer{ ._current = { ._clip = &clip, ._cursor = LocateTime( clip, seconds, true ), ._weight = 1.f } };
            PoseEvaluator evaluator;
            evaluator.evaluate( animator.skeleton(), { &layer, 1u } );
            return vector<mat4<F32>>( evaluator.palette().data(), evaluator.palette().data() + evaluator.palette().size() );
        };
        SkinPaletteTable table;
        const auto draws = [&component, &table]( const std::span<const mat4<F32>> palette )
        {
            const std::span<const float4> values = table.buildAll();
            if ( component.skinPaletteOffset() + palette.size() * 4u > values.size() )
            {
                return false;
            }

            bool ret = true;
            for ( size_t i = 0u; i < palette.size(); ++i )
            {
                mat4<F32> stored;
                std::memcpy( &stored, values.data() + component.skinPaletteOffset() + i * 4u, sizeof( stored ) );
                ret = ret && stored.compare( palette[i], MATRIX_TOLERANCE );
            }
            return ret;
        };

        // The first clip is selected on load, so a draw before the first fixed tick still has a pose
        CHECK( component.animationIndex() == 0u );
        CHECK( component.skinPaletteOffset() == SkinPaletteTable::INVALID_OFFSET );

        table.beginFrame();
        component.requestSkinPalette( table );
        CHECK( draws( expected( 0u, 0.0 ) ) );
        const PoseKey firstPose = component.pose();
        CHECK( firstPose.valid() );
        CHECK( component.previousPose() == firstPose );

        // Motion vectors compare against the pose that was drawn, even if it belongs to another clip
        REQUIRE( component.playAnimation( 1u ) );
        table.beginFrame();
        component.requestSkinPalette( table );
        CHECK( draws( expected( 1u, 0.0 ) ) );
        const PoseKey secondPose = component.pose();
        CHECK_FALSE( secondPose == firstPose );
        CHECK( component.previousPose() == firstPose );
        CHECK( table.findPrevious( firstPose ) == 0u );
        constexpr U32 CURRENT_BASE  = 1000u;
        constexpr U32 PREVIOUS_BASE = 5000u;
        component.placeSkinPalettes( CURRENT_BASE, PREVIOUS_BASE );
        CHECK( component.skinPaletteOffset() == CURRENT_BASE );
        CHECK( component.previousSkinPaletteOffset() == PREVIOUS_BASE );

        // The same pose twice in a row reads one palette
        table.beginFrame();
        component.requestSkinPalette( table );
        component.placeSkinPalettes( CURRENT_BASE, PREVIOUS_BASE );
        CHECK( component.previousSkinPaletteOffset() == component.skinPaletteOffset() );
        CHECK( component.pose() == secondPose );
        CHECK( component.previousPose() == secondPose );
        CHECK( table.valueCount() == animator.skeleton().paletteSize() * 4u );

        // The buffer lost the last frame
        REQUIRE( component.playAnimation( 0u ) );
        component.resetTimers( 110.0 );
        table.beginFrame();
        component.requestSkinPalette( table );
        CHECK( draws( expected( 0u, 0.11 ) ) );
        component.placeSkinPalettes( CURRENT_BASE, SkinPaletteTable::INVALID_OFFSET );
        CHECK( component.previousSkinPaletteOffset() == CURRENT_BASE );

        // The usual case: the clip plays on
        const PoseKey earlierPose = component.pose();
        component.resetTimers( 120.0 );
        table.beginFrame();
        component.requestSkinPalette( table );
        CHECK( draws( expected( 0u, 0.12 ) ) );
        CHECK_FALSE( component.pose() == earlierPose );
        CHECK( component.previousPose() == earlierPose );
        CHECK( table.findPrevious( earlierPose ) == 0u );

        // The clock is still at 120 ms. Holding the first baked frame must not share its key with time zero.
        const PoseKey runningPose = component.pose();
        component.holdAnimationAt( 1.f / ANIMATION_TICKS_PER_SECOND );
        REQUIRE( component.renderedFrameIndex() == 0u );
        table.beginFrame();
        component.requestSkinPalette( table );
        const BoneMatrices& held = animator.transformMatrices( 0u, 0u );
        REQUIRE( held.size() >= animator.skeleton().paletteSize() );
        CHECK( draws( { held.data(), animator.skeleton().paletteSize() } ) );
        CHECK_FALSE( component.pose() == firstPose );
        CHECK_FALSE( component.pose() == runningPose );

        component.playAnimations( true );
        table.beginFrame();
        component.requestSkinPalette( table );
        CHECK( draws( expected( 0u, 0.12 ) ) );
        CHECK( component.pose() == runningPose );

        vector<Line> lines;
        component.skeletonLines( lines );
        CHECK( lines.size() + 1u == animator.skeleton().jointCount() );
        component.setAnimator( &animator );
        CHECK( component.animationIndex() == 0u );

        SceneAnimator empty{ false };
        AnimationComponent clipless{ nullptr, context };
        clipless.setAnimator( &empty );
        CHECK_FALSE( clipless.playAnimation( 0u ) );
        CHECK( clipless.renderedFrameIndex() == 0u );
        clipless.skeletonLines( lines );
        CHECK( lines.empty() );
    }

    TEST_CASE( "A skin palette table finds the poses of this frame and the last one", "[animation]" )
    {
        // Enough poses to grow the lookup more than once
        constexpr U32 POSE_COUNT  = 1000u;
        constexpr U64 SOURCE      = 7u;
        constexpr U32 VALUE_COUNT = 4u;

        const SceneAnimator animator{ false };
        SkinPaletteTable table;
        for ( U64 frame = 0u; frame < 3u; ++frame )
        {
            table.beginFrame();
            CHECK( table.valueCount() == 0u );
            CHECK( table.jobs().empty() );

            // Half of the poses were there in the last frame
            const U64 firstPose = frame * POSE_COUNT / 2u;
            bool isFound     = true;
            bool isKept      = true;
            bool isForgotten = true;
            for ( U32 i = 0u; i < POSE_COUNT; ++i )
            {
                const PoseKey pose{ ._source = SOURCE, ._pose = firstPose + i };
                isForgotten = isForgotten && table.find( pose ) == SkinPaletteTable::INVALID_OFFSET;
                const U32 offset = table.addBindPose( pose, animator );
                isFound = isFound && offset == i * VALUE_COUNT;

                const U32 expected = frame > 0u && i < POSE_COUNT / 2u ? (i + POSE_COUNT / 2u) * VALUE_COUNT : SkinPaletteTable::INVALID_OFFSET;
                isKept = isKept && table.findPrevious( pose ) == expected;
            }
            for ( U32 i = 0u; i < POSE_COUNT; ++i )
            {
                isFound = isFound && table.find( { ._source = SOURCE, ._pose = firstPose + i } ) == i * VALUE_COUNT;
            }
            CHECK( isForgotten );
            CHECK( isFound );
            CHECK( isKept );
            CHECK( table.find( { ._source = SOURCE + 1u, ._pose = firstPose } ) == SkinPaletteTable::INVALID_OFFSET );
            CHECK( table.valueCount() == POSE_COUNT * VALUE_COUNT );
            CHECK( table.jobs().size() == POSE_COUNT );
        }
    }

    TEST_CASE( "Matrix and dual-quaternion palettes share one table", "[animation]" )
    {
        mat4<F32> matrix = MAT4_IDENTITY;
        matrix.setTranslation( 2.f, 4.f, 6.f );
        DualQuaternion rotation;
        REQUIRE( Util::ToDualQuaternion( matrix, rotation.a, rotation.b ) );

        const SceneAnimator matrices{ false };
        const SceneAnimator quaternions{ true };
        SkinPaletteTable table;
        table.beginFrame();
        const std::span<const mat4<F32>> palette{ &matrix, 1u };
        CHECK( table.add( { ._source = 1u }, quaternions, palette ) == 0u );
        CHECK( table.add( { ._source = 2u }, matrices, palette ) == 2u );
        // The bind pose is what the identity transform produces in either format
        CHECK( table.addBindPose( { ._source = 3u }, quaternions ) == 6u );
        CHECK( table.addBindPose( { ._source = 4u }, matrices ) == 8u );

        const std::span<const float4> values = table.buildAll();
        REQUIRE( values.size() == 12u );
        CHECK( values[0] == rotation.a._elements );
        CHECK( values[1] == rotation.b._elements );
        CHECK( std::memcmp( &values[2], &matrix, sizeof( matrix ) ) == 0 );
        CHECK( std::abs( values[6].w ) == 1.f );
        CHECK( values[7].xyz == VECTOR3_ZERO );
        CHECK( std::memcmp( &values[8], &MAT4_IDENTITY, sizeof( matrix ) ) == 0 );
    }

    namespace
    {
        constexpr F32 BAKE_STEP_SECONDS = 1.f / ANIMATION_TICKS_PER_SECOND;

        /// A component that plays the first clip of a greybox character
        struct HeldClipFixture
        {
            explicit HeldClipFixture( const F32 clipSeconds )
            {
                GreyboxCharacterDescriptor descriptor{};
                descriptor._partialClips        = true;
                descriptor._clipDurationSeconds = clipSeconds;
                GreyboxCharacter character      = BuildGreyboxCharacter( descriptor );
                Attorney::SceneAnimatorTestAccess::RegisterAnimations( _animator, MOV( character._clips ) );
                REQUIRE( _animator.init( _context, MOV( character._root ) ) );
                _component.setAnimator( &_animator );
                Attorney::AnimationSystemTestAccess::SetComponents( _system, { &_component } );
            }

            void step()
            {
                _system.PreUpdate( 16.f );
                _system.Update( 16.f );
            }

            [[nodiscard]] U32 frameAt( const F32 seconds )
            {
                _component.holdAnimationAt( seconds );
                return _component.renderedFrameIndex();
            }

            [[nodiscard]] U32 frameCount() const { return _component.getCurrentAnimation().frameCount(); }

            Application _app;
            PlatformContext _context{ _app };
            ECS::ECSEngine _engine;
            SceneAnimator _animator{ false };
            AnimationComponent _component{ nullptr, _context };
            AnimationSystem _system{ _engine, _context };
        };

        /// The largest difference between two poses in any element of any joint's matrix
        [[nodiscard]] F32 PoseDifference( const BoneMatrices& a, const BoneMatrices& b )
        {
            REQUIRE( a.size() == b.size() );
            F32 difference = 0.f;
            for ( size_t joint = 0u; joint < a.size(); ++joint )
            {
                for ( U8 i = 0u; i < 16u; ++i )
                {
                    difference = std::max( difference, std::abs( a[joint].mat[i] - b[joint].mat[i] ) );
                }
            }
            return difference;
        }
    } // namespace

    TEST_CASE( "A held clip shows the pose of its time without wrapping", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        // Baked frame N shows the clip N + 1 steps after its start, so the last of 40 is the start again
        constexpr F32 CLIP_SECONDS = 2.f;
        constexpr U32 START_FRAME  = 39u;
        constexpr U32 END_FRAME    = 38u;
        HeldClipFixture fixture{ CLIP_SECONDS };
        AnimationComponent& component = fixture._component;
        REQUIRE( fixture.frameCount() == START_FRAME + 1u );

        SECTION( "It shows the frame baked for that time, both ways" )
        {
            for ( const U32 frame : { 0u, 1u, 2u, END_FRAME, 2u, 1u, 0u } )
            {
                INFO( "frame " << frame );
                CHECK( fixture.frameAt( (frame + 1u) * BAKE_STEP_SECONDS ) == frame );
                CHECK( fixture.frameAt( (frame + 1.4f) * BAKE_STEP_SECONDS ) == frame );
            }
        }

        SECTION( "Its start is the pose of time zero" )
        {
            CHECK( fixture.frameAt( 0.f ) == START_FRAME );
            CHECK( fixture.frameAt( 0.4f * BAKE_STEP_SECONDS ) == START_FRAME );

            const vector<BoneMatrices>& baked = component.getCurrentAnimation().transformMatrices();
            const BoneMatrices start          = Attorney::SceneAnimatorTestAccess::PoseAt( fixture._animator, 0u, 0.0 );
            CHECK( PoseDifference( baked[START_FRAME], start ) < 1e-3f );
            CHECK( PoseDifference( baked[0u], start ) > 1e-2f );
        }

        SECTION( "Times outside the clip stop at its ends" )
        {
            CHECK( fixture.frameAt( CLIP_SECONDS ) == END_FRAME );
            CHECK( fixture.frameAt( CLIP_SECONDS * 1.5f ) == END_FRAME );
            CHECK( fixture.frameAt( std::numeric_limits<F32>::infinity() ) == END_FRAME );
            CHECK( fixture.frameAt( -1.f ) == START_FRAME );
            CHECK( fixture.frameAt( std::numeric_limits<F32>::quiet_NaN() ) == START_FRAME );
        }

        SECTION( "Updates keep the frame and report the change once" )
        {
            fixture.step();
            component.holdAnimationAt( 3.f * BAKE_STEP_SECONDS );
            CHECK_FALSE( component.playAnimations() );
            REQUIRE( component.renderedFrameIndex() == 2u );
            fixture.step();
            CHECK( component.frameTicked() );
            CHECK( component.renderedFrameIndex() == 2u );
            fixture.step();
            CHECK_FALSE( component.frameTicked() );
            CHECK( component.renderedFrameIndex() == 2u );
        }

        SECTION( "A hold before the first update takes precedence over a reversed offset" )
        {
            component.timeOffset( 0.5f );
            component.playInReverse( true );
            component.holdAnimationAt( 3.f * BAKE_STEP_SECONDS );
            fixture.step();
            CHECK( component.renderedFrameIndex() == 2u );
            CHECK_FALSE( component.playAnimations() );
            fixture.step();
            CHECK_FALSE( component.frameTicked() );
        }

        SECTION( "Playing again goes on from the clock, not from the held pose" )
        {
            for ( U32 i = 0u; i < 20u; ++i )
            {
                fixture.step();
            }
            const U32 before = component.renderedFrameIndex();
            REQUIRE( before > 2u );
            component.holdAnimationAt( 1.5f );
            REQUIRE( component.renderedFrameIndex() > before + 10u );
            for ( U32 i = 0u; i < 50u; ++i )
            {
                fixture.step();
            }
            component.playAnimations( true );
            fixture.step();
            CHECK( component.renderedFrameIndex() >= before );
            CHECK( component.renderedFrameIndex() <= before + 1u );
        }

        SECTION( "Another clip starts at its first frame and waits there until something plays it" )
        {
            component.holdAnimationAt( 1.f );
            REQUIRE( component.playAnimation( 1u ) );
            fixture.step();
            fixture.step();
            CHECK( component.renderedFrameIndex() == 0u );
            component.playAnimations( true );
            for ( U32 i = 0u; i < 20u; ++i )
            {
                fixture.step();
            }
            CHECK( component.renderedFrameIndex() > 2u );
        }

        SECTION( "A clip chosen just before is held too" )
        {
            REQUIRE( component.playAnimation( 1u ) );
            component.holdAnimationAt( 2.f * BAKE_STEP_SECONDS );
            CHECK( component.renderedFrameIndex() == 1u );
            fixture.step();
            CHECK( component.renderedFrameIndex() == 1u );
        }

        SECTION( "Nothing to hold is no error" )
        {
            AnimationComponent bare{ nullptr, fixture._context };
            bare.holdAnimationAt( 1.f );
            CHECK( bare.renderedFrameIndex() == 0u );

            SceneAnimator empty{ false };
            bare.setAnimator( &empty );
            bare.holdAnimationAt( 1.f );
            CHECK( bare.renderedFrameIndex() == 0u );
        }
    }

    TEST_CASE( "A held clip keeps its times when the playback speed changes", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        HeldClipFixture fixture{ 2.f };
        const D64 importedSpeed = fixture._animator.animationSpeed( 0u );
        for ( const D64 factor : { 0.5, 1.0, 2.0 } )
        {
            INFO( "speed factor " << factor );
            fixture._animator.adjustAnimationSpeedTo( 0u, importedSpeed * factor );
            CHECK( fixture.frameAt( 0.f ) == 39u );
            CHECK( fixture.frameAt( 1.f ) == 19u );
            CHECK( fixture.frameAt( 5.f ) == 38u );
        }
    }

    TEST_CASE( "A clip of whole bake steps has its exact start despite rounding", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        // 82 bake steps, but ( 82 / 20.0 ) * 30 is slightly less than 123
        constexpr D64 DURATION_TICKS = 123.0;
        constexpr U32 START_FRAME    = 81u;
        aiAnimation animation;
        animation.mName           = aiString( "slide" );
        animation.mTicksPerSecond = 30.0;
        animation.mDuration       = DURATION_TICKS;
        animation.mNumChannels    = 1u;
        animation.mChannels       = new aiNodeAnim*[1]{};
        aiNodeAnim* channel       = new aiNodeAnim();
        animation.mChannels[0]    = channel;
        channel->mNodeName        = aiString( "slider" );
        channel->mNumPositionKeys = 2u;
        channel->mPositionKeys    = new aiVectorKey[2]{ aiVectorKey( 0.0, aiVector3D( 0.f ) ), aiVectorKey( DURATION_TICKS, aiVector3D( 1.f, 0.f, 0.f ) ) };
        channel->mNumRotationKeys = 1u;
        channel->mRotationKeys    = new aiQuatKey[1]{ aiQuatKey( 0.0, aiQuaternion() ) };
        channel->mNumScalingKeys  = 1u;
        channel->mScalingKeys     = new aiVectorKey[1]{ aiVectorKey( 0.0, aiVector3D( 1.f ) ) };

        Bone_uptr root  = std::make_unique<Bone>( "slide_scene", nullptr );
        Bone* slider    = new Bone( "slider", root.get() );
        slider->_boneID = 0u;

        vector<std::unique_ptr<AnimEvaluator>> clips;
        clips.emplace_back( std::make_unique<AnimEvaluator>( &animation, 0u ) );

        Application app;
        PlatformContext context{ app };
        SceneAnimator animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( clips ) );
        REQUIRE( animator.init( context, MOV( root ) ) );
        REQUIRE( animator.frameCount( 0u ) == START_FRAME + 1u );

        const auto bakedX = [&animator]( const D64 seconds )
        {
            return animator.transformMatrices( 0u, animator.bakedFrameNear( 0u, seconds ) )[0].getRow( 3 ).x;
        };
        CHECK( bakedX( 0.0 ) == 0.f );
        CHECK( bakedX( 2.05 ) == Catch::Approx( 0.5f ) );
        CHECK( bakedX( 4.1 ) == Catch::Approx( 81.f / 82.f ) );
        CHECK( animator.skeletonLines( 0u, START_FRAME ).back()._positionEnd.x == 0.f );

        animator.adjustAnimationSpeedBy( 0u, 50.0 );
        const U32 middle = animator.bakedFrameNear( 0u, 2.05 );
        REQUIRE( middle == 40u );
        CHECK( animator.skeletonLines( 0u, middle ).back()._positionEnd.x == Catch::Approx( 0.5f ) );
    }

    TEST_CASE( "A held clip that is no whole number of bake steps starts one step in", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        // The bake adds a frame at 1.05 s, which wraps to 0.03 s: neither the start nor the end
        constexpr F32 CLIP_SECONDS = 1.02f;
        HeldClipFixture fixture{ CLIP_SECONDS };
        REQUIRE( fixture.frameCount() == 21u );
        CHECK( fixture.frameAt( 0.f ) == 0u );
        CHECK( fixture.frameAt( BAKE_STEP_SECONDS ) == 0u );
        CHECK( fixture.frameAt( CLIP_SECONDS ) == 19u );
        CHECK( fixture.frameAt( 5.f ) == 19u );
    }

    TEST_CASE( "A held clip with a single baked frame always shows it", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        HeldClipFixture fixture{ 0.04f };
        REQUIRE( fixture.frameCount() == 1u );
        for ( const F32 seconds : { -1.f, 0.f, 0.02f, 0.04f, 3.f } )
        {
            CHECK( fixture.frameAt( seconds ) == 0u );
        }
    }

    TEST_CASE( "A time offset shifts the clip time and wraps with the clip", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application     app{};
        PlatformContext context{ app };
        ECS::ECSEngine  engine{};
        AnimationSystem system{ engine, context };

        GreyboxCharacter character = BuildGreyboxCharacter( GreyboxCharacterDescriptor{} );
        SceneAnimator    animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );

        const AnimEvaluator& clip = animator.animationByIndex( 0u );
        REQUIRE( clip.frameCount() > 2u );
        const F32 clipSeconds = to_F32( clip.duration() / clip.ticksPerSecond() );

        AnimationComponent unshifted{ nullptr, context };
        AnimationComponent halfway{ nullptr, context };
        AnimationComponent wholeClip{ nullptr, context };
        for ( AnimationComponent* component : { &unshifted, &halfway, &wholeClip } )
        {
            component->setAnimator( &animator );
        }
        halfway.timeOffset( 0.5f * clipSeconds );
        wholeClip.timeOffset( clipSeconds );
        Attorney::AnimationSystemTestAccess::SetComponents( system, { &unshifted, &halfway, &wholeClip } );

        const bool previousGlobalState = system.getAnimationState();
        SCOPE_EXIT
        {
            system.toggleAnimationState( previousGlobalState );
        };
        system.toggleAnimationState( true );

        system.Update( 0.f );
        CHECK( unshifted.renderedFrameIndex() == 0u );
        CHECK( halfway.renderedFrameIndex() + 1u >= clip.frameCount() / 2u );
        CHECK( halfway.renderedFrameIndex() <= clip.frameCount() / 2u + 1u );
        CHECK( wholeClip.renderedFrameIndex() == unshifted.renderedFrameIndex() );

        SECTION( "Paused and zero-speed parts resample both directions at the same playback time" )
        {
            using Access = Attorney::AnimationSystemTestAccess;
            unshifted.playAnimations( false );
            halfway.animationSpeed( 0.f );
            halfway.timeOffset( 0.f );
            const D64 positionMS = 250.0 * clipSeconds;
            for ( AnimationComponent* const part : { &unshifted, &halfway } )
            {
                part->resetTimers( positionMS );
                REQUIRE( Access::TakeChange( *part ).has_value() );
            }
            system.Update( 0.f );
            const U32 forward = unshifted.renderedFrameIndex();
            REQUIRE( halfway.renderedFrameIndex() == forward );

            const auto edit = [&halfway]( const std::string_view name, const bool value )
            {
                for ( EditorComponentField& field : halfway.editorComponent().fields() )
                {
                    if ( field._name == name )
                    {
                        if ( field._type != EditorComponentFieldType::BUTTON )
                        {
                            REQUIRE( field._basicType == PushConstantType::BOOL );
                            field.set( value );
                            REQUIRE( field.get<bool>() == value );
                        }
                        field._onUndoRedo( name );
                        return;
                    }
                }
                FAIL( "Missing animation field" );
            };

            edit( "Resync All Siblings", true );
            for ( const bool reverse : { true, false } )
            {
                Access::SetDirection( unshifted, reverse );
                edit( "Play Animations In Reverse", reverse );
                system.PreUpdate( 16.f );
                system.Update( 16.f );
                CHECK( halfway.renderedFrameIndex() == unshifted.renderedFrameIndex() );
                CHECK( ( halfway.renderedFrameIndex() != forward ) == reverse );
                CHECK( halfway.parentTimeStamp() == positionMS );
                CHECK( unshifted.parentTimeStamp() == positionMS );
                CHECK( halfway.frameTicked() );

                U32 count = 0u;
                Access::EmitEvents( halfway, [&count]( const ECS::CustomEvent& event )
                {
                    if ( event._type == ECS::CustomEvent::Type::AnimationUpdated )
                    {
                        return;
                    }

                    if ( count == 0u )
                    {
                        CHECK( event._type == ECS::CustomEvent::Type::AnimationChanged );
                        CHECK( event._dataPair._first == 0u );
                    }
                    else
                    {
                        CHECK( event._type == ECS::CustomEvent::Type::AnimationReSync );
                    }
                    ++count;
                } );
                CHECK( count == ( reverse ? 2u : 1u ) );
            }
        }

        SECTION( "Changing the offset while paused moves the rendered frame" )
        {
            unshifted.playAnimations( false );
            unshifted.timeOffset( 0.5f * clipSeconds );
            system.Update( 0.f );
            CHECK( unshifted.renderedFrameIndex() == halfway.renderedFrameIndex() );
        }
    }

    TEST_CASE( "Animation clips are chosen by name, and unknown names keep the current clip", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application     app{};
        PlatformContext context{ app };

        GreyboxCharacterDescriptor descriptor{};
        descriptor._partialClips = true;

        GreyboxCharacter character = BuildGreyboxCharacter( descriptor );
        SceneAnimator    animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );
        REQUIRE( animator.animations().size() == 2u );

        AnimationComponent component{ nullptr, context };
        component.setAnimator( &animator );
        REQUIRE( component.animationIndex() == 0u );

        CHECK( component.playAnimation( animator.animationByIndex( 1u ).name() ) );
        CHECK( component.animationIndex() == 1u );
        CHECK_FALSE( component.playAnimation( "no_such_clip" ) );
        CHECK( component.animationIndex() == 1u );

        AnimationComponent withoutAnimator{ nullptr, context };
        CHECK_FALSE( withoutAnimator.playNextAnimation() );
        CHECK_FALSE( withoutAnimator.playPreviousAnimation() );
    }

    TEST_CASE( "Reversing mixed clips notifies each part without replaying siblings", "[animation]" )
    {
        using Access = Attorney::AnimationSystemTestAccess;
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application     app{};
        PlatformContext context{ app };

        GreyboxCharacter character = BuildGreyboxCharacter( {} );
        SceneAnimator    animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );

        AnimationComponent first{ nullptr, context };
        AnimationComponent second{ nullptr, context };
        first.setAnimator( &animator );
        second.setAnimator( &animator );
        second.applyAnimationChangeToAllMeshes( false );
        REQUIRE( second.playAnimation( 1u ) );
        const std::optional<ECS::CustomEvent> firstClip  = Access::TakeChange( first );
        const std::optional<ECS::CustomEvent> secondClip = Access::TakeChange( second );
        REQUIRE( firstClip.has_value() );
        REQUIRE( secondClip.has_value() );
        CHECK( firstClip->_dataPair._first == 0u );
        CHECK( secondClip->_dataPair._first == 0u );

        first.resetTimers( 125.0 );
        second.resetTimers( 375.0 );
        for ( AnimationComponent* part : { &first, &second } )
        {
            Access::SetDirection( *part, true );
            const std::optional<ECS::CustomEvent> event = Access::TakeChange( *part );
            REQUIRE( event.has_value() );
            CHECK( event->_type == ECS::CustomEvent::Type::AnimationChanged );
            CHECK( event->_flag == part->animationIndex() );
            CHECK( event->_dataPair._first == 0u );
            CHECK( event->_dataPair._second == 1u );
            Access::SetDirection( *part, true );
            CHECK_FALSE( Access::TakeChange( *part ).has_value() );
        }
        CHECK( first.animationIndex() == 0u );
        CHECK( second.animationIndex() == 1u );
        CHECK( first.parentTimeStamp() == 125.0 );
        CHECK( second.parentTimeStamp() == 375.0 );
        CHECK( first.applyAnimationChangeToAllMeshes() );
        CHECK_FALSE( second.applyAnimationChangeToAllMeshes() );

        REQUIRE( first.playAnimation( 1u ) );
        Access::SetDirection( first, false );
        const std::optional<ECS::CustomEvent> change = Access::TakeChange( first );
        REQUIRE( change.has_value() );
        CHECK( change->_dataPair._first == 1u );
        CHECK( change->_dataPair._second == 0u );
    }

    TEST_CASE( "An invalid animation speed preview falls back to one", "[animation][editor][undo]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application        app{};
        PlatformContext    context{ app };
        AnimationComponent root{ nullptr, context };
        auto& fields = root.editorComponent().fields();
        const auto field = std::ranges::find_if( fields, []( const EditorComponentField& candidate )
        {
            return candidate._name == "Animation Speed";
        } );
        REQUIRE( field != fields.end() );
        REQUIRE( field->_captureBeforeEdit );
        const F32 invalid = -1.f;
        const F32 initial = root.animationSpeed();
        const auto preview = field->_undoDataSetterFactory( &initial, &invalid );
        preview( &invalid );
        CHECK( root.animationSpeed() == 1.f );
    }

    TEST_CASE( "Animation speeds of zero survive XML round trips", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application     app{};
        PlatformContext context{ app };

        AnimationComponent saved{ nullptr, context };
        saved.animationSpeed( 0.f );

        XML::Document doc{};
        const XML::Node node = doc.root().appendChild( "ANIMATION" );
        saved.saveToXML( node );

        AnimationComponent loaded{ nullptr, context };
        loaded.animationSpeed( 2.f );
        loaded.loadFromXML( node );
        CHECK( loaded.animationSpeed() == 0.f );

        SECTION( "Speeds above the editor range survive XML round trips" )
        {
            saved.animationSpeed( 150.f );
            XML::Document wideDoc{};
            const XML::Node wideNode = wideDoc.root().appendChild( "ANIMATION" );
            saved.saveToXML( wideNode );

            AnimationComponent wideLoaded{ nullptr, context };
            wideLoaded.loadFromXML( wideNode );
            CHECK( wideLoaded.animationSpeed() == 150.f );
        }

        SECTION( "Negative and non-finite XML speeds fall back to one" )
        {
            const XML::Node speedNode = node.firstChild().child( "Animation__Speed" );
            REQUIRE( speedNode.valid() );

            speedNode.setValue( -5.f );
            AnimationComponent negativeLoaded{ nullptr, context };
            negativeLoaded.animationSpeed( 2.f );
            negativeLoaded.loadFromXML( node );
            CHECK( negativeLoaded.animationSpeed() == 1.f );

            for ( const F32 nonFiniteValue : { std::numeric_limits<F32>::quiet_NaN(), std::numeric_limits<F32>::infinity() } )
            {
                speedNode.setValue( nonFiniteValue );
                AnimationComponent nonFiniteLoaded{ nullptr, context };
                nonFiniteLoaded.loadFromXML( node );
                CHECK( nonFiniteLoaded.animationSpeed() == 1.f );
            }
        }
    }

    TEST_CASE( "Time offsets above the editor range survive XML round trips", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application     app{};
        PlatformContext context{ app };

        AnimationComponent saved{ nullptr, context };
        saved.timeOffset( 601.f );

        XML::Document doc{};
        const XML::Node node = doc.root().appendChild( "ANIMATION" );
        saved.saveToXML( node );

        AnimationComponent loaded{ nullptr, context };
        loaded.loadFromXML( node );
        CHECK( loaded.timeOffset() == 601.f );

        SECTION( "Negative and non-finite XML offsets fall back to zero" )
        {
            const XML::Node offsetNode = node.firstChild().child( "Time__Offset" );
            REQUIRE( offsetNode.valid() );

            offsetNode.setValue( -5.f );
            AnimationComponent negativeLoaded{ nullptr, context };
            negativeLoaded.timeOffset( 12.f );
            negativeLoaded.loadFromXML( node );
            CHECK( negativeLoaded.timeOffset() == 0.f );

            for ( const F32 nonFiniteValue : { std::numeric_limits<F32>::quiet_NaN(), std::numeric_limits<F32>::infinity() } )
            {
                offsetNode.setValue( nonFiniteValue );
                AnimationComponent nonFiniteLoaded{ nullptr, context };
                nonFiniteLoaded.loadFromXML( node );
                CHECK( nonFiniteLoaded.timeOffset() == 0.f );
            }
        }
    }

    TEST_CASE( "Large animation speeds do not overflow PreUpdate timestamps", "[animation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application     app{};
        PlatformContext context{ app };
        ECS::ECSEngine  engine{};
        AnimationSystem system{ engine, context };

        GreyboxCharacter character = BuildGreyboxCharacter( GreyboxCharacterDescriptor{} );
        SceneAnimator    animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
        REQUIRE( animator.init( context, MOV( character._root ) ) );

        const AnimEvaluator& clip = animator.animationByIndex( 0u );
        AnimationComponent component{ nullptr, context };
        component.setAnimator( &animator );
        component.animationSpeed( std::numeric_limits<F32>::max() * 0.5f );
        Attorney::AnimationSystemTestAccess::SetComponents( system, { &component } );

        const bool previousGlobalState = system.getAnimationState();
        SCOPE_EXIT
        {
            system.toggleAnimationState( previousGlobalState );
        };
        system.toggleAnimationState( true );

        system.PreUpdate( 16.f );
        system.Update( 16.f );
        CHECK( std::isfinite( Attorney::AnimationSystemTestAccess::CurrentTimeStamp( component ) ) );
        CHECK( component.renderedFrameIndex() < clip.frameCount() );
    }
} // namespace Divide
