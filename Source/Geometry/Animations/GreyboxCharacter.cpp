// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GreyboxCharacter.h"
#include "Headers/Skeleton.h"

#include <assimp/anim.h>
#include "Utility/Headers/Localization.h"

namespace Divide::Animation
{
    namespace
    {
        constexpr F32 PI = 3.14159265358979f;
        constexpr I32 SCENE_ROOT = -1;

        /// SplitMix64, so results do not depend on the standard library's distributions
        class GreyboxRandom
        {
        public:
            explicit GreyboxRandom( const U64 seed ) noexcept : _state( seed ) {}

            [[nodiscard]] U64 next() noexcept
            {
                U64 z = (_state += 0x9E3779B97F4A7C15ull);
                z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ull;
                z = (z ^ (z >> 27u)) * 0x94D049BB133111EBull;
                return z ^ (z >> 31u);
            }

            [[nodiscard]] F32 range( const F32 min, const F32 max ) noexcept
            {
                const F32 unit = to_F32( next() >> 40u ) / to_F32( 1u << 24u );
                return min + (max - min) * unit;
            }

            [[nodiscard]] float3 direction() noexcept
            {
                const float3 ret{ range( -1.f, 1.f ), range( -1.f, 1.f ), range( -1.f, 1.f ) };
                return ret.lengthSquared() > 1e-4f ? Normalized( ret ) : float3( 0.f, 1.f, 0.f );
            }

        private:
            U64 _state;
        };

        struct BoneSpec
        {
            JointTransform _bind;
            string _name;
            I32 _parent{ SCENE_ROOT };
            F32 _length{ 0.f };
        };

        [[nodiscard]] quatf AxisAngle( const float3& axis, const F32 radians ) noexcept
        {
            quatf ret;
            ret.fromAxisAngle( axis, Angle::RADIANS_F{ radians } );
            return NormalizedRotation( ret );
        }

        [[nodiscard]] quatf Jitter( GreyboxRandom& random ) noexcept
        {
            const float3 axis = random.direction();
            const F32 radians = random.range( -Config::Animation::GREYBOX_BIND_JITTER_RADIANS,
                                              Config::Animation::GREYBOX_BIND_JITTER_RADIANS );
            return AxisAngle( axis, radians );
        }

        I32 AddChain( vector<BoneSpec>& specs, GreyboxRandom& random, const char* prefix, const I32 parent, const U16 count,
                      const float3& firstOffset, const quatf& firstRotation, const F32 chainLength )
        {
            I32 previous = parent;
            for ( U16 i = 0u; i < count; ++i )
            {
                BoneSpec& spec = specs.emplace_back();
                spec._name = Util::StringFormat( "{}_{}", prefix, i );
                spec._parent = previous;
                spec._length = chainLength / count;
                spec._bind._translation = i == 0u ? firstOffset : float3( 0.f, specs[to_size( previous )]._length, 0.f );
                spec._bind._rotation = NormalizedRotation( (i == 0u ? firstRotation : quatf{}) * Jitter( random ) );
                previous = to_I32( specs.size() ) - 1;
            }
            return previous;
        }

        void AddBoneGeometry( GreyboxCharacter& character, const mat4<F32>& bindGlobal, const BoneSpec& spec, const U8 boneIndex, const U8 parentBoneIndex, const U8 rings )
        {
            const U32 firstVertex = to_U32( character._positions.size() );
            for ( U8 ring = 0u; ring < rings; ++ring )
            {
                const F32 along = to_F32( ring ) / (rings - 1u);
                const F32 parentShare = parentBoneIndex == Bone::INVALID_BONE_IDX ? 0.f : 0.5f * (1.f - along);
                const U8 parentWeight = to_U8( std::lround( parentShare * 255.f ) );
                const U8 selfWeight = to_U8( 255u - parentWeight );

                constexpr F32 CORNERS[4][2] = { { -1.f, -1.f }, { 1.f, -1.f }, { 1.f, 1.f }, { -1.f, 1.f } };
                for ( const auto& corner : CORNERS )
                {
                    const float3 local{ corner[0] * Config::Animation::GREYBOX_BONE_HALF_WIDTH,
                                        along * spec._length,
                                        corner[1] * Config::Animation::GREYBOX_BONE_HALF_WIDTH };
                    character._positions.push_back( bindGlobal * local );
                    if ( parentWeight > 0u )
                    {
                        character._boneIndices.emplace_back( boneIndex, parentBoneIndex, U8_ZERO, U8_ZERO );
                        character._boneWeights.emplace_back( selfWeight, parentWeight, U8_ZERO, U8_ZERO );
                    }
                    else
                    {
                        character._boneIndices.emplace_back( boneIndex, U8_ZERO, U8_ZERO, U8_ZERO );
                        character._boneWeights.emplace_back( U8_MAX, U8_ZERO, U8_ZERO, U8_ZERO );
                    }
                }
            }

            // Counter-clockwise seen from outside, the engine's default front face
            for ( U8 ring = 0u; ring + 1u < rings; ++ring )
            {
                const U32 base = firstVertex + ring * 4u;
                for ( U32 side = 0u; side < 4u; ++side )
                {
                    const U32 a = base + side;
                    const U32 b = base + (side + 1u) % 4u;
                    character._indices.insert( character._indices.end(), { a, b + 4u, b, a, a + 4u, b + 4u } );
                }
            }

            const U32 top = firstVertex + (rings - 1u) * 4u;
            character._indices.insert( character._indices.end(), { firstVertex, firstVertex + 1u, firstVertex + 2u, firstVertex, firstVertex + 2u, firstVertex + 3u } );
            character._indices.insert( character._indices.end(), { top, top + 2u, top + 1u, top, top + 3u, top + 2u } );
        }

        [[nodiscard]] aiQuaternion ToAssimp( const quatf& value ) noexcept
        {
            return { value.W(), value.X(), value.Y(), value.Z() };
        }

        [[nodiscard]] aiVector3D ToAssimp( const float3& value ) noexcept
        {
            return { value.x, value.y, value.z };
        }

        [[nodiscard]] std::unique_ptr<AnimEvaluator> BuildGreyboxClip( const vector<BoneSpec>& specs, const GreyboxCharacterDescriptor& descriptor, const U8 clipIndex, GreyboxRandom& random )
        {
            const D64 durationTicks = to_D64( descriptor._clipDurationSeconds ) * to_D64( descriptor._keyRateHz );
            const U32 wholeKeyIntervals = to_U32( std::floor( durationTicks ) );
            const bool durationEndsOnGrid = to_D64( wholeKeyIntervals ) == durationTicks;
            const U32 keyCount = wholeKeyIntervals + 1u + (durationEndsOnGrid ? 0u : 1u);
            const F32 cycles = to_F32( 1u + clipIndex % 3u );

            aiAnimation animation;
            animation.mName = aiString( Util::StringFormat( "greybox_clip_{}", clipIndex ).c_str() );
            animation.mTicksPerSecond = descriptor._keyRateHz;
            animation.mDuration = durationTicks;
            const auto hasChannel = [&]( const size_t bone ) noexcept
            {
                return !descriptor._partialClips || clipIndex % 2u == 0u || bone % 4u != 3u;
            };

            animation.mNumChannels = 0u;
            for ( size_t b = 0u; b < specs.size(); ++b )
            {
                animation.mNumChannels += hasChannel( b ) ? 1u : 0u;
            }
            animation.mChannels = new aiNodeAnim*[animation.mNumChannels]{};

            U32 channelIndex = 0u;
            for ( size_t b = 0u; b < specs.size(); ++b )
            {
                const BoneSpec& spec = specs[b];
                const float3 axis = random.direction();
                const F32 amplitude = random.range( 0.1f, 0.6f );
                const F32 phase = random.range( 0.f, 2.f * PI );
                if ( !hasChannel( b ) )
                {
                    continue;
                }

                const bool animateTranslation = b == 0u;
                const bool animateScale = descriptor._animateScale && b % 3u == 1u;

                aiNodeAnim* channel = new aiNodeAnim();
                animation.mChannels[channelIndex++] = channel;
                channel->mNodeName = aiString( spec._name.c_str() );

                channel->mNumRotationKeys = keyCount;
                channel->mRotationKeys = new aiQuatKey[keyCount];
                channel->mNumPositionKeys = animateTranslation ? keyCount : 1u;
                channel->mPositionKeys = new aiVectorKey[channel->mNumPositionKeys];
                channel->mNumScalingKeys = animateScale ? keyCount : 1u;
                channel->mScalingKeys = new aiVectorKey[channel->mNumScalingKeys];

                for ( U32 k = 0u; k < keyCount; ++k )
                {
                    const D64 time = k == keyCount - 1u ? durationTicks : to_D64( k );
                    const F32 progress = to_F32( time / durationTicks );
                    const F32 wave = std::sin( 2.f * PI * cycles * progress + phase );

                    channel->mRotationKeys[k] = aiQuatKey( time, ToAssimp( NormalizedRotation( spec._bind._rotation * AxisAngle( axis, amplitude * wave ) ) ) );
                    if ( k < channel->mNumPositionKeys )
                    {
                        channel->mPositionKeys[k] = aiVectorKey( time, ToAssimp( spec._bind._translation + float3( 0.f, 0.05f * wave, 0.f ) * (animateTranslation ? 1.f : 0.f) ) );
                    }
                    if ( k < channel->mNumScalingKeys )
                    {
                        const F32 scale = animateScale ? 1.f + 0.15f * wave : 1.f;
                        channel->mScalingKeys[k] = aiVectorKey( time, aiVector3D( scale, scale, scale ) );
                    }
                }
            }

            // Assimp stores mTicksPerSecond as double; very small positive F32 rates
            // (for example 1e-16) round into IS_ZERO and the evaluator would fall back
            // to ANIMATION_TICKS_PER_SECOND, collapsing clip duration. Keep the
            // requested greybox rate on the constructed evaluator.
            auto evaluator = std::make_unique<AnimEvaluator>( &animation, clipIndex );
            evaluator->ticksPerSecond( to_D64( descriptor._keyRateHz ) );
            return evaluator;
        }
    } // namespace

    GreyboxCharacter BuildGreyboxCharacter( const GreyboxCharacterDescriptor& descriptor )
    {
        if ( !std::isfinite( descriptor._clipDurationSeconds ) || descriptor._clipDurationSeconds <= 0.f )
        {
            Console::errorfn( LOCALE_STR( "ERROR_ANIM_GREYBOXCHARACTER_CLIP_DURATION_MUST_BE_FINITE" ) );
            return {};
        }
        if ( !std::isfinite( descriptor._keyRateHz ) || descriptor._keyRateHz <= 0.f )
        {
            Console::errorfn( LOCALE_STR( "ERROR_ANIM_GREYBOXCHARACTER_KEY_RATE_MUST_BE_FINITE" ) );
            return {};
        }

        const D64 durationTicks = to_D64( descriptor._clipDurationSeconds ) * to_D64( descriptor._keyRateHz );
        if ( !std::isfinite( durationTicks ) ||
             durationTicks > to_D64( Config::Animation::MAX_GREYBOX_CLIP_KEY_COUNT - 1u ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_ANIM_GREYBOXCHARACTER_CLIP_DURATION_REQUIRES_MORE_THAN" ),
                              Config::Animation::MAX_GREYBOX_CLIP_KEY_COUNT );
            return {};
        }

        GreyboxRandom random( descriptor._seed );

        const U16 jointCount = std::clamp( descriptor._jointCount, GreyboxCharacterDescriptor::MIN_JOINTS, to_U16( Config::MAX_BONE_COUNT_PER_NODE ) );
        const U16 limbJoints = std::max( to_U16( 1u ), to_U16( (jointCount - 1u) / 6u ) );
        const U16 spineJoints = to_U16( jointCount - 1u - 4u * limbJoints );
        const U8 rings = std::max( to_U8( 2u ), descriptor._ringsPerJoint );

        vector<BoneSpec> specs;
        specs.reserve( jointCount );

        BoneSpec& pelvis = specs.emplace_back();
        pelvis._name = "root";
        pelvis._length = 0.15f;
        pelvis._bind._translation = { 0.f, 1.f, 0.f };
        pelvis._bind._rotation = Jitter( random );

        const F32 spineLength = 0.75f;
        const I32 head = AddChain( specs, random, "spine", 0, spineJoints, float3( 0.f, pelvis._length, 0.f ), quatf{}, spineLength );
        specs[to_size( head )]._name = "head";
        const I32 chest = spineJoints > 1u ? specs[to_size( head )]._parent : head;

        AddChain( specs, random, "leg_l", 0, limbJoints, float3(  0.12f, 0.f, 0.f ), AxisAngle( float3( 0.f, 0.f, 1.f ), PI ), 0.9f );
        AddChain( specs, random, "leg_r", 0, limbJoints, float3( -0.12f, 0.f, 0.f ), AxisAngle( float3( 0.f, 0.f, 1.f ), PI ), 0.9f );
        AddChain( specs, random, "arm_l", chest, limbJoints, float3(  0.05f, specs[to_size( chest )]._length, 0.f ), AxisAngle( float3( 0.f, 0.f, 1.f ), -0.5f * PI ), 0.7f );
        AddChain( specs, random, "arm_r", chest, limbJoints, float3( -0.05f, specs[to_size( chest )]._length, 0.f ), AxisAngle( float3( 0.f, 0.f, 1.f ),  0.5f * PI ), 0.7f );

        GreyboxCharacter ret;
        ret._skinnedJointCount = to_U16( specs.size() );

        ret._root = std::make_unique<Bone>( "greybox_scene", nullptr );
        ret._root->_localTransform = ToMatrix( { AxisAngle( float3( 0.f, 1.f, 0.f ), 0.3f ), float3( 0.5f, 0.f, -0.25f ), float3( 1.f ) } );

        vector<Bone*> bones( specs.size(), nullptr );
        vector<mat4<F32>> globals( specs.size() );
        const size_t vertexCount = specs.size() * rings * 4u;
        ret._positions.reserve( vertexCount );
        ret._boneIndices.reserve( vertexCount );
        ret._boneWeights.reserve( vertexCount );

        for ( size_t b = 0u; b < specs.size(); ++b )
        {
            const BoneSpec& spec = specs[b];
            Bone* parentBone = spec._parent == SCENE_ROOT ? ret._root.get() : bones[to_size( spec._parent )];
            const mat4<F32>& parentGlobal = spec._parent == SCENE_ROOT ? ret._root->_localTransform : globals[to_size( spec._parent )];

            Bone* bone = new Bone( spec._name, parentBone );
            bone->_boneID = to_U8( b );
            bone->_localTransform = ToMatrix( spec._bind );
            globals[b] = bone->_localTransform * parentGlobal;
            bone->_offsetMatrix = globals[b].getInverse();
            bones[b] = bone;

            const U8 parentBoneIndex = spec._parent == SCENE_ROOT ? Bone::INVALID_BONE_IDX : to_U8( spec._parent );
            AddBoneGeometry( ret, globals[b], spec, bone->_boneID, parentBoneIndex, rings );
        }

        Bone* helper = new Bone( "head_helper", bones[to_size( head )] );
        helper->_localTransform = ToMatrix( { quatf{}, float3( 0.f, 0.3f, 0.f ), float3( 1.f ) } );

        ret._clips.reserve( descriptor._clipCount );
        for ( U8 c = 0u; c < descriptor._clipCount; ++c )
        {
            ret._clips.emplace_back( BuildGreyboxClip( specs, descriptor, c, random ) );
        }

        return ret;
    }

} // namespace Divide::Animation
