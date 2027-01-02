// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PoseEvaluation.h"

namespace Divide::Animation
{
    JointTransform Interpolate( const JointTransform& a, const JointTransform& b, const F32 weight ) noexcept
    {
        const F32 sign = a._rotation.dot( b._rotation ) < 0.f ? -1.f : 1.f;

        JointTransform ret;
        ret._translation = Lerp( a._translation, b._translation, weight );
        ret._scale = Lerp( a._scale, b._scale, weight );
        ret._rotation = NormalizedRotation( a._rotation * (1.f - weight) + b._rotation * (weight * sign) );
        return ret;
    }

    D64 TimeInClip( const AnimationClip& clip, const D64 timeSeconds, const bool loop ) noexcept
    {
        const D64 duration = clip.duration();
        if ( duration <= 0.0 )
        {
            return 0.0;
        }
        if ( !loop )
        {
            return std::clamp( timeSeconds, 0.0, duration );
        }

        const D64 time = std::fmod( timeSeconds, duration );
        return time < 0.0 ? time + duration : time;
    }

    ClipCursor LocateTime( const AnimationClip& clip, const D64 timeSeconds, const bool loop ) noexcept
    {
        if ( clip.duration() <= 0.0 || clip.sampleCount() < 2u )
        {
            return {};
        }

        const D64 time       = TimeInClip( clip, timeSeconds, loop );
        const U32 lastSpan   = clip.sampleCount() - 2u;
        const U32 index      = std::min( to_U32( time * clip.sampleRate() ), lastSpan );
        const D64 spanStart  = SampleTime( clip, index );
        const D64 spanLength = SampleTime( clip, index + 1u ) - spanStart;
        return
        {
            ._from   = index,
            ._to     = index + 1u,
            ._weight = spanLength > 0.0 ? to_F32( std::clamp( (time - spanStart) / spanLength, 0.0, 1.0 ) ) : 0.f
        };
    }

    JointTransform SampleJoint( const AnimationClip& clip, const ClipCursor& cursor, const size_t joint ) noexcept
    {
        const JointTransform& from = clip.sample( cursor._from )[joint];
        return cursor._from == cursor._to ? from : Interpolate( from, clip.sample( cursor._to )[joint], cursor._weight );
    }

    void SampleClip( const AnimationClip& clip, const D64 timeSeconds, const bool loop, const std::span<JointTransform> poseOut ) noexcept
    {
        DIVIDE_ASSERT( poseOut.size() == clip.jointCount() );

        const ClipCursor cursor = LocateTime( clip, timeSeconds, loop );
        for ( size_t j = 0u; j < poseOut.size(); ++j )
        {
            poseOut[j] = SampleJoint( clip, cursor, j );
        }
    }

    void BlendPoses( const std::span<const JointTransform> a, const std::span<const JointTransform> b, const F32 weight, const std::span<JointTransform> poseOut ) noexcept
    {
        DIVIDE_ASSERT( a.size() == poseOut.size() && b.size() == poseOut.size() );

        for ( size_t j = 0u; j < poseOut.size(); ++j )
        {
            poseOut[j] = Interpolate( a[j], b[j], weight );
        }
    }

    void BlendPoses( const std::span<const JointTransform> a, const std::span<const JointTransform> b, const std::span<const F32> jointWeights, const std::span<JointTransform> poseOut ) noexcept
    {
        DIVIDE_ASSERT( a.size() == poseOut.size() && b.size() == poseOut.size() && jointWeights.size() == poseOut.size() );

        for ( size_t j = 0u; j < poseOut.size(); ++j )
        {
            poseOut[j] = Interpolate( a[j], b[j], jointWeights[j] );
        }
    }

    void LocalToModel( const Skeleton& skeleton, const std::span<const JointTransform> localPose, const std::span<mat4<F32>> modelOut, const JointIndex firstJoint ) noexcept
    {
        DIVIDE_ASSERT( localPose.size() == skeleton.jointCount() && modelOut.size() == skeleton.jointCount() );

        const std::span<const JointIndex> parents = skeleton.parents();
        for ( size_t j = firstJoint; j < parents.size(); ++j )
        {
            const JointIndex parent = parents[j];
            modelOut[j] = parent == INVALID_JOINT ? ToMatrix( localPose[j] )
                                                  : ToMatrix( localPose[j] ) * modelOut[parent];
        }
    }

    bool ModelToLocal( const Skeleton& skeleton, const std::span<const mat4<F32>> model, const std::span<JointTransform> localPoseOut ) noexcept
    {
        DIVIDE_ASSERT( model.size() == skeleton.jointCount() && localPoseOut.size() == skeleton.jointCount() );

        bool ret = true;
        const std::span<const JointIndex> parents = skeleton.parents();
        for ( size_t j = 0u; j < parents.size(); ++j )
        {
            const JointIndex parent = parents[j];
            const mat4<F32> local = parent == INVALID_JOINT ? model[j]
                                                            : model[j] * model[parent].getInverse();
            ret = DecomposeJointMatrix( local, localPoseOut[j] ) && ret;
        }

        return ret;
    }

    void BuildSkinPalette( const Skeleton& skeleton, const std::span<const mat4<F32>> model, const std::span<mat4<F32>> paletteOut ) noexcept
    {
        DIVIDE_ASSERT( model.size() == skeleton.jointCount() && paletteOut.size() == skeleton.paletteSize() );

        const std::span<const JointIndex> paletteJoints = skeleton.paletteJoints();
        const std::span<const mat4<F32>> inverseBind = skeleton.inverseBind();
        for ( size_t p = 0u; p < paletteOut.size(); ++p )
        {
            const JointIndex joint = paletteJoints[p];
            paletteOut[p] = joint == INVALID_JOINT ? MAT4_IDENTITY : inverseBind[p] * model[joint];
        }
    }

    void EvaluateLayers( const Skeleton& skeleton, const std::span<const PoseLayer> layers, const std::span<JointTransform> localPoseOut ) noexcept
    {
        DIVIDE_ASSERT( localPoseOut.size() == skeleton.jointCount() );

        const auto weightOf = []( const PoseSource& source, const size_t joint ) noexcept
        {
            return source._jointWeights.empty() ? source._weight : source._weight * source._jointWeights[joint];
        };

        const std::span<const JointTransform> bindPose = skeleton.bindPose();
        for ( size_t joint = 0u; joint < localPoseOut.size(); ++joint )
        {
            JointTransform pose = bindPose[joint];
            for ( const PoseLayer& layer : layers )
            {
                const PoseSource& current  = layer._current;
                const PoseSource& previous = layer._previous;
                const F32 currentWeight    = weightOf( current, joint );
                const F32 previousWeight   = weightOf( previous, joint );
                const F32 weight           = currentWeight + previousWeight;
                if ( weight <= 0.f )
                {
                    continue;
                }

                JointTransform sample{};
                if ( previousWeight <= 0.f )
                {
                    sample = SampleJoint( *current._clip, current._cursor, joint );
                }
                else
                {
                    sample = SampleJoint( *previous._clip, previous._cursor, joint );
                    if ( currentWeight > 0.f )
                    {
                        sample = Interpolate( sample, SampleJoint( *current._clip, current._cursor, joint ), currentWeight / weight );
                    }
                }
                // The two shares of a full layer can add up to slightly less than one
                pose = weight >= 1.f - EPSILON_F32 ? sample : Interpolate( pose, sample, weight );
            }
            localPoseOut[joint] = pose;
        }
    }

    void PoseEvaluator::evaluate( const Skeleton& skeleton, const std::span<const PoseLayer> layers )
    {
        _local.resize( skeleton.jointCount() );
        EvaluateLayers( skeleton, layers, _local );
        evaluate( skeleton, std::span<const JointTransform>{ _local.data(), _local.size() } );
    }

    void PoseEvaluator::evaluate( const Skeleton& skeleton, const std::span<const JointTransform> localPose )
    {
        _model.resize( skeleton.jointCount() );
        _palette.resize( skeleton.paletteSize() );

        LocalToModel( skeleton, localPose, _model );
        BuildSkinPalette( skeleton, _model, _palette );
    }

} // namespace Divide::Animation
