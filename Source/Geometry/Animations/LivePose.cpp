// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/LivePose.h"
#include "Headers/SkinBounds.h"

namespace Divide::Animation
{
    namespace
    {
        [[nodiscard]] bool SamePose( const std::span<const JointTransform> a, const std::span<const JointTransform> b ) noexcept
        {
            return std::equal( a.begin(), a.end(), b.begin(), b.end(), []( const JointTransform& x, const JointTransform& y ) noexcept
            {
                return x._rotation._elements == y._rotation._elements && x._translation == y._translation && x._scale == y._scale;
            } );
        }

        /// Blends between two ticks normalise too, so the ticks must not differ from them in size
        void CopyPose( const std::span<const JointTransform> pose, vector<JointTransform>& poseOut )
        {
            poseOut.assign( pose.data(), pose.data() + pose.size() );
            for ( JointTransform& transform : poseOut )
            {
                transform._rotation = NormalizedRotation( transform._rotation );
            }
        }
    } // namespace

    LivePose::LivePose( const Skeleton& skeleton )
        : _skeleton( skeleton )
        , _id( to_U64( GUIDWrapper::generateGUID() ) )
    {
    }

    bool LivePose::set( const std::span<const JointTransform> localPose )
    {
        if ( localPose.empty() || localPose.size() != _skeleton.jointCount() )
        {
            return false;
        }

        if ( _current._local.empty() )
        {
            CopyPose( localPose, _current._local );
            _current._evaluator.evaluate( _skeleton, _current._local );
            _previous = _current;
            return true;
        }

        CopyPose( localPose, _next );
        _hasNext = true;
        return true;
    }

    void LivePose::advance( const U64 tick )
    {
        if ( _tick == tick )
        {
            return;
        }
        _tick = tick;

        const bool moves = std::exchange( _hasNext, false ) && !SamePose( _next, _current._local );
        if ( !moves && !_moving )
        {
            return;
        }

        std::swap( _previous, _current );
        if ( moves )
        {
            std::swap( _current._local, _next );
            _current._evaluator.evaluate( _skeleton, _current._local );
        }
        else
        {
            _current = _previous;
        }
        _moving        = moves;
        _betweenFactor = -1.f;
        ++_revision;
    }

    const PoseEvaluator& LivePose::between( const F32 factor )
    {
        if ( !_moving || factor >= 1.f )
        {
            return _current._evaluator;
        }

        const F32 weight = std::max( factor, 0.f );
        if ( _betweenFactor != weight )
        {
            _betweenFactor = weight;
            _between._local.resize( _current._local.size() );
            BlendPoses( _previous._local, _current._local, weight, _between._local );
            _between._evaluator.evaluate( _skeleton, _between._local );
        }
        return _between._evaluator;
    }

    BoundingBox LivePose::skinBounds( const SkinBounds& bounds ) const noexcept
    {
        if ( !_moving )
        {
            return PoseSkinBounds( bounds, _current._evaluator.palette() );
        }

        const auto view = []( const Tick& tick ) noexcept
        {
            return SkinnedPose{ ._local = { tick._local.data(), tick._local.size() }, ._palette = tick._evaluator.palette() };
        };
        return TweenSkinBounds( bounds, _skeleton, view( _previous ), view( _current ) );
    }

    PoseKey LivePose::key( const F32 factor ) const noexcept
    {
        PoseKey ret = key();
        if ( _moving && factor < 1.f )
        {
            // Never the bits of zero, which stand for the current tick
            ret._pose |= std::bit_cast<U32>( 1.f + std::max( factor, 0.f ) );
        }
        return ret;
    }

} // namespace Divide::Animation
