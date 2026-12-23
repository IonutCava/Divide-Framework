// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/BlendedPose.h"
#include "Headers/PoseEvaluation.h"
#include "Headers/SkinPaletteTable.h"

namespace Divide::Animation
{
    BlendedPose::BlendedPose( const Skeleton& skeleton, const std::span<const AnimationClip> clips, const bool useDualQuaternions )
        : _local( skeleton.jointCount() )
        , _model( skeleton.jointCount(), MAT4_IDENTITY )
        , _clips( clips )
        , _skeleton( skeleton )
        , _useDualQuaternions( useDualQuaternions )
    {
        for ( Palette& palette : _palettes )
        {
            palette._matrices.resize( skeleton.paletteSize(), MAT4_IDENTITY );
            if ( useDualQuaternions )
            {
                palette._dualQuaternions.resize( skeleton.paletteSize() );
            }
        }
    }

    void BlendedPose::StartFade( Layer& layerInOut, const ClipTime& target, const F32 fadeSeconds ) noexcept
    {
        if ( fadeSeconds <= 0.f )
        {
            layerInOut._previous = {};
            layerInOut._current  = target;
            layerInOut._fade     = 1.f;
            return;
        }

        // An interrupted fade continues from whichever of its clips shows the most
        if ( layerInOut._fade >= 0.5f )
        {
            layerInOut._previous = layerInOut._current;
        }
        layerInOut._current       = target;
        layerInOut._fade          = 0.f;
        layerInOut._fadePerSecond = 1.f / fadeSeconds;
    }

    void BlendedPose::syncBase( const Playback& playback ) noexcept
    {
        Layer& base = _layers[0];
        if ( base._current._clip != playback._baseClip )
        {
            base._previous = {};
            base._fade     = 1.f;
        }
        base._current = { ._seconds = playback._baseSeconds, ._clip = playback._baseClip };
        _reverse      = playback._reverse;
    }

    D64 BlendedPose::crossfadeBase( const Playback& from, const U32 targetClip, const D64 startSeconds, const F32 fadeSeconds ) noexcept
    {
        DIVIDE_ASSERT( targetClip < _clips.size() );

        syncBase( from );

        Layer& base = _layers[0];
        if ( fadeSeconds > 0.f && base._previous._clip == targetClip )
        {
            std::swap( base._previous, base._current );
            base._fade          = 1.f - base._fade;
            base._fadePerSecond = 1.f / fadeSeconds;
            return base._current._seconds;
        }

        StartFade( base, { ._seconds = startSeconds, ._clip = targetClip }, fadeSeconds );
        return startSeconds;
    }

    void BlendedPose::playLayer( const U8 layer, const LayerClip& clip, const std::span<const F32> jointWeights )
    {
        DIVIDE_ASSERT( layer > 0u && layer < MAX_LAYERS && clip._clip < _clips.size() );
        DIVIDE_ASSERT( jointWeights.empty() || jointWeights.size() == _skeleton.jointCount() );

        // A short clip still has to reach its full weight before it fades out again
        const F32 longestFade = clip._loop ? F32_MAX : to_F32( _clips[clip._clip].duration() * 0.5 );
        const F32 fadeSeconds = std::min( clip._fadeSeconds, longestFade );
        const ClipTime target{ ._clip = clip._clip, ._loop = clip._loop };

        Layer& entry = _layers[layer];
        if ( entry._weight > 0.f )
        {
            StartFade( entry, target, fadeSeconds );
        }
        else
        {
            StartFade( entry, target, 0.f );
        }

        entry._weight          = fadeSeconds > 0.f ? entry._weight : 1.f;
        entry._weightPerSecond = fadeSeconds > 0.f ? 1.f / fadeSeconds : 0.f;
        entry._fadeOutSeconds  = fadeSeconds;
        entry._jointWeights.assign( jointWeights.data(), jointWeights.data() + jointWeights.size() );
    }

    void BlendedPose::stopLayer( const U8 layer, const F32 fadeSeconds ) noexcept
    {
        DIVIDE_ASSERT( layer > 0u && layer < MAX_LAYERS );

        Layer& entry = _layers[layer];
        if ( fadeSeconds > 0.f )
        {
            entry._weightPerSecond = -1.f / fadeSeconds;
        }
        else
        {
            entry = {};
        }
    }

    void BlendedPose::advance( const Playback& playback ) noexcept
    {
        syncBase( playback );

        const F32 seconds  = to_F32( playback._deltaSeconds );
        const D64 clipStep = playback._deltaSeconds * playback._speed;
        for ( size_t i = 0u; i < _layers.size(); ++i )
        {
            Layer& layer = _layers[i];
            if ( layer._current._clip == NO_CLIP )
            {
                continue;
            }

            if ( layer._previous._clip != NO_CLIP )
            {
                layer._previous._seconds += clipStep;
                layer._fade = std::min( layer._fade + seconds * layer._fadePerSecond, 1.f );
                if ( layer._fade >= 1.f )
                {
                    layer._previous = {};
                }
            }

            if ( i == 0u )
            {
                // Its clip time comes from the character
                continue;
            }

            layer._current._seconds += clipStep;
            if ( !layer._current._loop )
            {
                const D64 remaining = _clips[layer._current._clip].duration() - layer._current._seconds;
                if ( remaining <= 0.0 )
                {
                    layer = {};
                    continue;
                }
                if ( layer._weightPerSecond >= 0.f && remaining <= to_D64( layer._fadeOutSeconds ) * playback._speed )
                {
                    layer._weightPerSecond = -1.f / layer._fadeOutSeconds;
                }
            }

            layer._weight = std::min( layer._weight + seconds * layer._weightPerSecond, 1.f );
            if ( layer._weight <= 0.f && layer._weightPerSecond < 0.f )
            {
                layer = {};
            }
        }
    }

    void BlendedPose::evaluate() noexcept
    {
        struct Source
        {
            const AnimationClip* _clip{ nullptr };
            ClipCursor _cursor{};
        };
        struct ActiveLayer
        {
            Source _current{};
            Source _previous{};
            const Layer* _layer{ nullptr };
        };

        const auto locate = [this]( const ClipTime& time ) -> Source
        {
            if ( time._clip == NO_CLIP )
            {
                return {};
            }
            const AnimationClip& clip = _clips[time._clip];
            return { &clip, LocateTime( clip, _reverse ? clip.duration() - time._seconds : time._seconds, time._loop ) };
        };

        std::array<ActiveLayer, MAX_LAYERS> active{};
        size_t activeCount = 0u;
        for ( const Layer& layer : _layers )
        {
            if ( layer._current._clip != NO_CLIP )
            {
                active[activeCount++] = { locate( layer._current ), locate( layer._previous ), &layer };
            }
        }

        const std::span<const JointTransform> bindPose = _skeleton.bindPose();
        for ( size_t joint = 0u; joint < _local.size(); ++joint )
        {
            JointTransform pose = bindPose[joint];
            for ( size_t i = 0u; i < activeCount; ++i )
            {
                const Layer& layer = *active[i]._layer;
                const bool isBase  = &layer == _layers.data();
                const F32 weight   = isBase ? 1.f : layer._weight * (layer._jointWeights.empty() ? 1.f : layer._jointWeights[joint]);
                if ( weight <= 0.f )
                {
                    continue;
                }

                const Source& current  = active[i]._current;
                const Source& previous = active[i]._previous;
                JointTransform sample  = SampleJoint( *current._clip, current._cursor, joint );
                if ( previous._clip != nullptr )
                {
                    sample = Interpolate( SampleJoint( *previous._clip, previous._cursor, joint ), sample, layer._fade );
                }
                pose = weight >= 1.f ? sample : Interpolate( pose, sample, weight );
            }
            _local[joint] = pose;
        }

        _currentPalette  = _drawnPalette == 0u ? 1u : 0u;
        Palette& palette = _palettes[_currentPalette];
        LocalToModel( _skeleton, _local, _model );
        BuildSkinPalette( _skeleton, _model, palette._matrices );
        for ( size_t i = 0u; i < palette._dualQuaternions.size(); ++i )
        {
            Util::ToDualQuaternion( palette._matrices[i], palette._dualQuaternions[i].a, palette._dualQuaternions[i].b );
        }
        ++_revision;
    }

    bool BlendedPose::active() const noexcept
    {
        return _layers[0]._previous._clip != NO_CLIP ||
               std::any_of( _layers.begin() + 1u, _layers.end(), []( const Layer& layer ) { return layer._current._clip != NO_CLIP; } );
    }

    std::span<const mat4<F32>> BlendedPose::palette() const noexcept
    {
        if ( _revision == 0u )
        {
            return {};
        }

        const vector<mat4<F32>>& matrices = _palettes[_currentPalette]._matrices;
        return { matrices.data(), matrices.size() };
    }

    const vector<Line>& BlendedPose::skeletonLines()
    {
        if ( std::exchange( _linesRevision, _revision ) != _revision )
        {
            _lines.clear();
            const std::span<const JointIndex> parents = _skeleton.parents();
            for ( size_t joint = 0u; joint < parents.size(); ++joint )
            {
                if ( parents[joint] != INVALID_JOINT )
                {
                    _lines.push_back
                    ( {
                        ._positionStart = _model[parents[joint]].getRow( 3 ).xyz,
                        ._positionEnd   = _model[joint].getRow( 3 ).xyz,
                        ._colourStart   = DefaultColours::RED_U8,
                        ._colourEnd     = DefaultColours::RED_U8,
                        ._widthStart    = 2.f,
                        ._widthEnd      = 2.f
                    } );
                }
            }
        }
        return _lines;
    }

    bool BlendedPose::claimUpdate( const U64 updateIndex ) noexcept
    {
        return std::exchange( _updateIndex, updateIndex ) != updateIndex;
    }

    BlendedPose::Offsets BlendedPose::write( SkinPaletteTable& tableInOut )
    {
        if ( std::exchange( _writtenFrame, tableInOut.frame() ) != tableInOut.frame() )
        {
            _written._current  = addPalette( _palettes[_currentPalette], tableInOut );
            _written._previous = writeLastDrawn( tableInOut );
            _drawnPalette      = _currentPalette;
        }
        return _written;
    }

    U32 BlendedPose::writeLastDrawn( SkinPaletteTable& tableInOut ) const
    {
        return _drawnPalette == NOT_DRAWN ? SkinPaletteTable::INVALID_OFFSET : addPalette( _palettes[_drawnPalette], tableInOut );
    }

    U32 BlendedPose::addPalette( const Palette& palette, SkinPaletteTable& tableInOut ) const
    {
        if ( _useDualQuaternions )
        {
            return tableInOut.add( std::span<const DualQuaternion>{ palette._dualQuaternions.data(), palette._dualQuaternions.size() } );
        }
        return tableInOut.add( std::span<const mat4<F32>>{ palette._matrices.data(), palette._matrices.size() } );
    }

    bool MaskFromJoint( const Skeleton& skeleton, const U64 jointNameHash, vector<F32>& jointWeightsOut )
    {
        const JointIndex root = skeleton.findJoint( jointNameHash );
        if ( root == INVALID_JOINT )
        {
            return false;
        }

        // Parents come first, so one pass reaches every descendant
        const std::span<const JointIndex> parents = skeleton.parents();
        jointWeightsOut.assign( parents.size(), 0.f );
        jointWeightsOut[root] = 1.f;
        for ( size_t joint = to_size( root ) + 1u; joint < parents.size(); ++joint )
        {
            if ( parents[joint] != INVALID_JOINT )
            {
                jointWeightsOut[joint] = jointWeightsOut[parents[joint]];
            }
        }
        return true;
    }

} // namespace Divide::Animation
