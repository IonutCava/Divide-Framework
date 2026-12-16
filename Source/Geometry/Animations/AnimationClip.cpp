// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/AnimationClip.h"
#include "Headers/AnimationEvaluator.h"

namespace Divide::Animation
{
    namespace
    {
        constexpr D64 GRID_TOLERANCE = 1e-3;
        constexpr D64 SAMPLE_COUNT_TOLERANCE = 1e-4;
        constexpr F32 UNIT_SCALE_TOLERANCE = 1e-4f;

        /// A shorter terminal span ends the clip; it does not change the regular key grid.
        template<typename Key>
        [[nodiscard]] bool HasTerminalDurationKey( const vector<Key>& keys, const D64 durationTicks )
        {
            return keys.size() > 2u && std::abs( keys.back().mTime - durationTicks ) <= GRID_TOLERANCE;
        }

        template<typename Key>
        void CollectSmallestGap( const vector<Key>& keys, const D64 durationTicks, D64& smallestGap )
        {
            const size_t keyCount = keys.size() - (HasTerminalDurationKey( keys, durationTicks ) ? 1u : 0u);
            for ( size_t i = 1u; i < keyCount; ++i )
            {
                const D64 gap = keys[i].mTime - keys[i - 1u].mTime;
                if ( gap > 0.0 )
                {
                    smallestGap = std::min( smallestGap, gap );
                }
            }
        }

        template<typename Key>
        [[nodiscard]] bool KeysOnGrid( const vector<Key>& keys, const D64 gridStep, const D64 durationTicks )
        {
            const size_t keyCount = keys.size() - (HasTerminalDurationKey( keys, durationTicks ) ? 1u : 0u);
            for ( size_t i = 0u; i < keyCount; ++i )
            {
                const Key& key = keys[i];
                const D64 steps = key.mTime / gridStep;
                if ( std::abs( steps - std::round( steps ) ) > GRID_TOLERANCE )
                {
                    return false;
                }
            }

            return true;
        }

        struct KeySpan
        {
            size_t _key{ 0u };
            size_t _nextKey{ 0u };
            D64    _factor{ 0.0 };
        };

        /// Matches AnimEvaluator::evaluate: past the last key, blend towards the first key over the rest of the clip.
        /// Samples are built in increasing time, so the search resumes from the previous sample's key.
        template<typename Key>
        [[nodiscard]] KeySpan FindKeys( const vector<Key>& keys, const D64 ticks, const D64 durationTicks, size_t& cursor )
        {
            KeySpan ret{};
            if ( ticks <= keys.front().mTime )
            {
                cursor = 0u;
                return ret;
            }

            ret._key = cursor;
            while ( ret._key + 1u < keys.size() && ticks >= keys[ret._key + 1u].mTime )
            {
                ++ret._key;
            }
            cursor = ret._key;

            ret._nextKey = (ret._key + 1u) % keys.size();
            D64 span = keys[ret._nextKey].mTime - keys[ret._key].mTime;
            if ( span < 0.0 )
            {
                span += durationTicks;
            }
            if ( span > 0.0 )
            {
                ret._factor = std::clamp( (ticks - keys[ret._key].mTime) / span, 0.0, 1.0 );
            }

            return ret;
        }

        [[nodiscard]] float3 ToFloat3( const aiVector3D& value ) noexcept
        {
            return { value.x, value.y, value.z };
        }

        [[nodiscard]] quatf ToQuat( const aiQuaternion& value ) noexcept
        {
            return { value.x, value.y, value.z, value.w };
        }

        [[nodiscard]] float3 EvaluateVector( const vector<aiVectorKey>& keys, const D64 ticks, const D64 durationTicks, const float3& fallback, size_t& cursor )
        {
            if ( keys.empty() )
            {
                return fallback;
            }

            const KeySpan span = FindKeys( keys, ticks, durationTicks, cursor );
            return Lerp( ToFloat3( keys[span._key].mValue ), ToFloat3( keys[span._nextKey].mValue ), to_F32( span._factor ) );
        }

        [[nodiscard]] quatf EvaluateRotation( const vector<aiQuatKey>& keys, const D64 ticks, const D64 durationTicks, size_t& cursor )
        {
            if ( keys.empty() )
            {
                return quatf{};
            }

            const KeySpan span = FindKeys( keys, ticks, durationTicks, cursor );
            return NormalizedRotation( Slerp( ToQuat( keys[span._key].mValue ), ToQuat( keys[span._nextKey].mValue ), to_F32( span._factor ) ) );
        }

        [[nodiscard]] bool IsUnitScale( const float3& scale ) noexcept
        {
            return std::abs( scale.x - 1.f ) <= UNIT_SCALE_TOLERANCE &&
                   std::abs( scale.y - 1.f ) <= UNIT_SCALE_TOLERANCE &&
                   std::abs( scale.z - 1.f ) <= UNIT_SCALE_TOLERANCE;
        }
    } // namespace

    F32 DetectKeyGridRate( const AnimEvaluator& source ) noexcept
    {
        const D64 ticksPerSecond = source.ticksPerSecond();
        const D64 durationTicks = source.duration();
        if ( ticksPerSecond <= 0.0 )
        {
            return 0.f;
        }

        D64 smallestGap = std::numeric_limits<D64>::max();
        for ( const AnimationChannel& channel : source.channels() )
        {
            CollectSmallestGap( channel._positionKeys, durationTicks, smallestGap );
            CollectSmallestGap( channel._rotationKeys, durationTicks, smallestGap );
            CollectSmallestGap( channel._scalingKeys, durationTicks, smallestGap );
        }

        if ( smallestGap == std::numeric_limits<D64>::max() )
        {
            return 0.f;
        }

        for ( const AnimationChannel& channel : source.channels() )
        {
            if ( !KeysOnGrid( channel._positionKeys, smallestGap, durationTicks ) ||
                 !KeysOnGrid( channel._rotationKeys, smallestGap, durationTicks ) ||
                 !KeysOnGrid( channel._scalingKeys, smallestGap, durationTicks ) )
            {
                return 0.f;
            }
        }

        D64 rate = ticksPerSecond / smallestGap;
        if ( std::abs( rate - std::round( rate ) ) <= GRID_TOLERANCE )
        {
            rate = std::round( rate );
        }

        return to_F32( rate );
    }

    F32 ChooseSampleRate( const F32 keyGridRateHz ) noexcept
    {
        constexpr F32 MIN_RATE = Config::Animation::MIN_SAMPLE_RATE_HZ;
        constexpr F32 MAX_RATE = Config::Animation::MAX_SAMPLE_RATE_HZ;
        constexpr F32 RATIO_TOLERANCE = 1e-4f;

        if ( keyGridRateHz <= 0.f )
        {
            return MIN_RATE;
        }

        const F32 rate = keyGridRateHz <= MAX_RATE
                       ? keyGridRateHz * std::ceil( MIN_RATE / keyGridRateHz - RATIO_TOLERANCE )
                       : keyGridRateHz / std::ceil( keyGridRateHz / MAX_RATE - RATIO_TOLERANCE );
        // The tolerance absorbs float noise in the detected grid, so a rate within it of a limit lands on the limit
        return std::clamp( rate, MIN_RATE, MAX_RATE );
    }

    U32 SampleCountFor( const D64 durationSeconds, const F32 sampleRateHz ) noexcept
    {
        if ( durationSeconds <= 0.0 || sampleRateHz <= 0.f )
        {
            return 2u;
        }

        const D64 periods = durationSeconds * sampleRateHz;
        const D64 wholePeriods = std::round( periods );
        if ( std::abs( periods - wholePeriods ) <= SAMPLE_COUNT_TOLERANCE )
        {
            return std::max( 2u, to_U32( wholePeriods ) + 1u );
        }

        return std::max( 2u, to_U32( std::floor( periods ) ) + 2u );
    }

    D64 SampleTime( const AnimationClip& clip, const U32 sampleIndex ) noexcept
    {
        if ( sampleIndex + 1u >= clip.sampleCount() || clip.sampleRate() <= 0.f )
        {
            return clip.duration();
        }

        return std::min( sampleIndex / to_D64( clip.sampleRate() ), clip.duration() );
    }

    bool BuildClip( const Skeleton& skeleton, const AnimEvaluator& source, AnimationClip& out )
    {
        out = {};
        if ( skeleton.empty() )
        {
            return false;
        }

        const D64 ticksPerSecond = source.ticksPerSecond() > 0.0 ? source.ticksPerSecond() : 1.0;
        const D64 durationTicks = std::max( source.duration(), 0.0 );

        out._name = source.name();
        out._nameHash = _ID( out._name.c_str() );
        out._duration = durationTicks / ticksPerSecond;
        out._jointCount = to_U32( skeleton.jointCount() );
        out._sampleRate = ChooseSampleRate( DetectKeyGridRate( source ) );
        out._sampleCount = SampleCountFor( out._duration, out._sampleRate );

        const std::span<const JointTransform> bindPose = skeleton.bindPose();
        vector<const AnimationChannel*> jointChannels( skeleton.jointCount(), nullptr );
        for ( const AnimationChannel& channel : source.channels() )
        {
            const JointIndex joint = skeleton.findJoint( channel._nameKey );
            if ( joint != INVALID_JOINT )
            {
                jointChannels[joint] = &channel;
            }
        }

        struct ChannelCursors
        {
            size_t _position{ 0u };
            size_t _rotation{ 0u };
            size_t _scale{ 0u };
        };
        vector<ChannelCursors> cursors( skeleton.jointCount() );

        out._samples.resize( to_size( out._sampleCount ) * out._jointCount );
        for ( U32 s = 0u; s < out._sampleCount; ++s )
        {
            const D64 ticks = out._duration > 0.0 ? SampleTime( out, s ) * ticksPerSecond : 0.0;
            JointTransform* sampleOut = out._samples.data() + to_size( s ) * out._jointCount;
            for ( U32 j = 0u; j < out._jointCount; ++j )
            {
                const AnimationChannel* channel = jointChannels[j];
                JointTransform& transform = sampleOut[j];
                if ( channel == nullptr )
                {
                    transform = bindPose[j];
                    continue;
                }

                // Like AnimEvaluator::evaluate, a channel replaces the whole local transform: a key kind it lacks takes the identity value.
                // The importer also drops a scale track whose keys are all 1, which must stay 1 rather than become the bind scale.
                ChannelCursors& cursor = cursors[j];
                transform._translation = EvaluateVector( channel->_positionKeys, ticks, durationTicks, float3( 0.f ), cursor._position );
                transform._rotation = EvaluateRotation( channel->_rotationKeys, ticks, durationTicks, cursor._rotation );
                transform._scale = EvaluateVector( channel->_scalingKeys, ticks, durationTicks, float3( 1.f ), cursor._scale );
                CanonicalizeReflection( transform );
                out._hasScale = out._hasScale || !IsUnitScale( transform._scale );
            }
        }

        for ( size_t j = 0u; j < out._jointCount && !out._hasScale; ++j )
        {
            out._hasScale = jointChannels[j] == nullptr && !IsUnitScale( bindPose[j]._scale );
        }

        return true;
    }

} // namespace Divide::Animation
