// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/BlendedPose.h"
#include "Headers/PoseEvaluation.h"
#include "Headers/SkinPaletteTable.h"

namespace Divide::Animation
{
    namespace
    {
        /// Shorter fades are never visible, and dividing by them could overflow
        constexpr F32 MIN_FADE_SECONDS = 1e-4f;

        [[nodiscard]] F32 UsableFade( const F32 seconds ) noexcept
        {
            return seconds < MIN_FADE_SECONDS ? 0.f : seconds;
        }
    } // namespace

    BlendedPose::BlendedPose( const Skeleton& skeleton, const std::span<const AnimationClip> clips, const bool useDualQuaternions )
        : _local( skeleton.jointCount() )
        , _model( skeleton.jointCount(), MAT4_IDENTITY )
        , _clips( clips )
        , _skeleton( skeleton )
        , _id( to_U64( GUIDWrapper::generateGUID() ) )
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

    void BlendedPose::StartCrossfade( Layer& layerInOut, LayerSource&& target, const F32 fadeSeconds ) noexcept
    {
        layerInOut._fadeSeconds = fadeSeconds;
        if ( fadeSeconds <= 0.f )
        {
            layerInOut._previous  = {};
            layerInOut._current   = MOV( target );
            layerInOut._crossfade = 1.f;
            return;
        }

        // An interrupted fade continues from whichever of its clips shows the most
        if ( layerInOut._crossfade >= 0.5f )
        {
            layerInOut._previous = MOV( layerInOut._current );
        }
        layerInOut._current   = MOV( target );
        layerInOut._crossfade = 0.f;
    }

    void BlendedPose::syncBase( const Playback& playback ) noexcept
    {
        Layer& base = _layers[0];
        if ( base._current._clip != playback._baseClip )
        {
            base._previous  = {};
            base._crossfade = 1.f;
        }
        base._weight           = 1.f;
        base._current._clip    = playback._baseClip;
        base._current._seconds = playback._baseSeconds;
        _reverse               = playback._reverse;
    }

    D64 BlendedPose::crossfadeBase( const Playback& from, const U32 targetClip, const D64 startSeconds, const F32 fadeSeconds ) noexcept
    {
        DIVIDE_ASSERT( targetClip < _clips.size() );

        syncBase( from );

        const F32 usableFade = UsableFade( fadeSeconds );
        Layer& base          = _layers[0];
        if ( usableFade > 0.f && base._previous._clip == targetClip )
        {
            std::swap( base._previous, base._current );
            base._crossfade   = 1.f - base._crossfade;
            base._fadeSeconds = usableFade;
            return base._current._seconds;
        }

        StartCrossfade( base, { ._seconds = startSeconds, ._clip = targetClip }, usableFade );
        return startSeconds;
    }

    void BlendedPose::playLayer( const U8 layer, const LayerClip& clip, const std::span<const F32> jointWeights )
    {
        DIVIDE_ASSERT( layer > 0u && layer < MAX_LAYERS && clip._clip < _clips.size() );
        DIVIDE_ASSERT( clip._loop || _clips[clip._clip].duration() > 0.0 );
        DIVIDE_ASSERT( jointWeights.empty() || jointWeights.size() == _skeleton.jointCount() );

        const F32 fadeSeconds      = UsableFade( clip._fadeSeconds );
        Layer& entry               = _layers[layer];
        const LayerSource& current = entry._current;
        const bool playsAlready    = clip._loop && current._loop && current._clip == clip._clip &&
                                     std::equal( jointWeights.begin(), jointWeights.end(), current._jointWeights.begin(), current._jointWeights.end() );
        if ( !playsAlready )
        {
            LayerSource target{ ._clip = clip._clip, ._loop = clip._loop };
            target._jointWeights.assign( jointWeights.data(), jointWeights.data() + jointWeights.size() );
            StartCrossfade( entry, MOV( target ), entry._weight > 0.f ? fadeSeconds : 0.f );
        }
        else if ( fadeSeconds <= 0.f )
        {
            entry._previous  = {};
            entry._crossfade = 1.f;
        }

        entry._maskID      = clip._maskID;
        entry._fadeSeconds = fadeSeconds;
        entry._stopping    = false;
        if ( fadeSeconds <= 0.f )
        {
            entry._weight = 1.f;
        }
    }

    bool BlendedPose::playsRequest( const U8 layer, const LayerClip& clip ) const noexcept
    {
        DIVIDE_ASSERT( layer > 0u && layer < MAX_LAYERS && clip._clip < _clips.size() );

        const Layer& entry = _layers[layer];
        return clip._loop &&
               entry._current._loop &&
               entry._current._clip == clip._clip &&
               entry._maskID == clip._maskID &&
               entry._fadeSeconds == UsableFade( clip._fadeSeconds ) &&
               !entry._stopping;
    }

    void BlendedPose::stopLayer( const U8 layer, const F32 fadeSeconds ) noexcept
    {
        DIVIDE_ASSERT( layer > 0u && layer < MAX_LAYERS );

        const F32 usableFade = UsableFade( fadeSeconds );
        Layer& entry         = _layers[layer];
        if ( usableFade > 0.f && entry._weight > 0.f )
        {
            entry._fadeSeconds = usableFade;
            entry._stopping    = true;
        }
        else
        {
            entry = {};
        }
    }

    void BlendedPose::advance( const Playback& playback ) noexcept
    {
        syncBase( playback );
        if ( playback._deltaSeconds == 0.0 )
        {
            return;
        }

        const D64 clipStep = playback._deltaSeconds * playback._speed;
        for ( size_t i = 0u; i < _layers.size(); ++i )
        {
            Layer& layer = _layers[i];
            if ( layer._previous._clip != NO_CLIP )
            {
                D64 fadeSeconds = layer._fadeSeconds;
                if ( i > 0u && !layer._current._loop && clipStep > 0.0 )
                {
                    fadeSeconds = std::min( fadeSeconds, _clips[layer._current._clip].duration() * 0.5 / playback._speed );
                }

                layer._previous._seconds += clipStep;
                layer._crossfade          = std::min( layer._crossfade + to_F32( playback._deltaSeconds / fadeSeconds ), 1.f );
                if ( layer._crossfade >= 1.f )
                {
                    layer._previous = {};
                }
            }

            // The character keeps the clip time of layer 0
            if ( i > 0u && layer._current._clip != NO_CLIP )
            {
                layer._current._seconds += clipStep;
                advanceUpperLayer( layer, playback );
            }
        }
    }

    void BlendedPose::advanceUpperLayer( Layer& layerInOut, const Playback& playback ) const noexcept
    {
        const F32 seconds = to_F32( playback._deltaSeconds );
        if ( layerInOut._stopping )
        {
            // A clip that does not loop holds its last frame if it ends before the fade does
            layerInOut._weight -= seconds / layerInOut._fadeSeconds;
            if ( layerInOut._weight <= 0.f )
            {
                layerInOut = {};
            }
            return;
        }

        if ( layerInOut._current._loop )
        {
            layerInOut._weight = layerInOut._fadeSeconds > 0.f ? std::min( layerInOut._weight + seconds / layerInOut._fadeSeconds, 1.f ) : 1.f;
            return;
        }

        const D64 duration  = _clips[layerInOut._current._clip].duration();
        const D64 remaining = duration - layerInOut._current._seconds;
        if ( remaining <= 0.0 )
        {
            layerInOut = {};
            return;
        }

        // Measured in clip time, so that a faster clip still reaches its full weight and ends together with its fade
        const D64 fadeLength = std::min( to_D64( layerInOut._fadeSeconds ) * playback._speed, duration * 0.5 );
        if ( fadeLength > 0.0 )
        {
            const F32 fadeIn   = layerInOut._weight + to_F32( playback._deltaSeconds * playback._speed / fadeLength );
            const F32 fadeOut  = to_F32( remaining / fadeLength );
            layerInOut._weight = std::min( { fadeIn, fadeOut, 1.f } );
        }
        else if ( layerInOut._fadeSeconds <= 0.f )
        {
            layerInOut._weight = 1.f;
        }
    }

    void BlendedPose::evaluate() noexcept
    {
        struct Sampler
        {
            const AnimationClip* _clip{ nullptr };
            const F32* _jointWeights{ nullptr };
            ClipCursor _cursor{};
            /// Share of this clip in every joint that its mask covers
            F32 _weight{ 0.f };

            [[nodiscard]] F32 weight( const size_t joint ) const noexcept
            {
                return _jointWeights != nullptr ? _weight * _jointWeights[joint] : _weight;
            }
        };
        struct ActiveLayer
        {
            Sampler _current{};
            Sampler _previous{};
        };

        const auto locate = [this]( const LayerSource& source, const F32 weight ) -> Sampler
        {
            if ( source._clip == NO_CLIP )
            {
                return {};
            }

            const AnimationClip& clip = _clips[source._clip];
            return
            {
                ._clip         = &clip,
                ._jointWeights = source._jointWeights.empty() ? nullptr : source._jointWeights.data(),
                ._cursor       = LocateTime( clip, _reverse ? clip.duration() - source._seconds : source._seconds, source._loop ),
                ._weight       = weight
            };
        };

        std::array<ActiveLayer, MAX_LAYERS> active{};
        size_t activeCount = 0u;
        for ( const Layer& layer : _layers )
        {
            if ( layer._current._clip != NO_CLIP )
            {
                active[activeCount++] =
                {
                    ._current  = locate( layer._current, layer._weight * layer._crossfade ),
                    ._previous = locate( layer._previous, layer._weight * (1.f - layer._crossfade) )
                };
            }
        }

        const std::span<const JointTransform> bindPose = _skeleton.bindPose();
        for ( size_t joint = 0u; joint < _local.size(); ++joint )
        {
            JointTransform pose = bindPose[joint];
            for ( size_t i = 0u; i < activeCount; ++i )
            {
                const Sampler& current   = active[i]._current;
                const Sampler& previous  = active[i]._previous;
                const F32 currentWeight  = current.weight( joint );
                const F32 previousWeight = previous.weight( joint );
                const F32 weight         = currentWeight + previousWeight;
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

    BlendedPose::Written BlendedPose::write( SkinPaletteTable& tableInOut )
    {
        if ( std::exchange( _writtenFrame, tableInOut.frame() ) != tableInOut.frame() )
        {
            _written._current      = addPalette( _palettes[_currentPalette], tableInOut );
            _written._currentPose  = { ._source = _id, ._pose = _revision };
            _written._previous     = writeLastDrawn( tableInOut );
            _written._previousPose = lastDrawnPose();
            _drawnPalette          = _currentPalette;
            _drawnRevision         = _revision;
        }
        return _written;
    }

    U32 BlendedPose::writeLastDrawn( SkinPaletteTable& tableInOut ) const
    {
        return _drawnPalette == NOT_DRAWN ? SkinPaletteTable::INVALID_OFFSET : addPalette( _palettes[_drawnPalette], tableInOut );
    }

    PoseKey BlendedPose::lastDrawnPose() const noexcept
    {
        return _drawnPalette == NOT_DRAWN ? PoseKey{} : PoseKey{ ._source = _id, ._pose = _drawnRevision };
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
