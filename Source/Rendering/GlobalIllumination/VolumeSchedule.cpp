// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/VolumeSchedule.h"

namespace Divide
{
    size_t PickVolume( const std::span<const VolumeCandidate> candidates, const U32 frame ) noexcept
    {
        size_t capturing = NO_VOLUME;
        size_t captured = NO_VOLUME;
        U64 longestWait = 0u;
        for ( size_t i = 0u; i < candidates.size(); ++i )
        {
            const VolumeCandidate& candidate = candidates[i];
            if ( !candidate._ready )
            {
                continue;
            }
            if ( !candidate._captured )
            {
                if ( capturing == NO_VOLUME || candidate._distance < candidates[capturing]._distance )
                {
                    capturing = i;
                }
                continue;
            }
            // Light changes matter most around the camera.
            const U64 wait = ( to_U64( candidate._waited ) + 1u ) * ( candidate._distance <= 0.f ? 2u : 1u );
            if ( captured == NO_VOLUME || wait > longestWait )
            {
                captured = i;
                longestWait = wait;
            }
        }
        if ( capturing == NO_VOLUME || ( captured != NO_VOLUME && frame % 4u == 3u ) )
        {
            return captured;
        }
        return capturing;
    }

    U32 FindFreeElements( const std::span<ElementBlock> used, const U32 begin, const U32 end, const U32 count ) noexcept
    {
        std::ranges::sort( used, {}, &ElementBlock::_first );
        U32 first = begin;
        for ( const ElementBlock& block : used )
        {
            if ( block._first >= first && block._first - first >= count )
            {
                return first;
            }
            first = std::max( first, block._first + block._count );
        }
        return first <= end && end - first >= count ? first : NO_ELEMENT;
    }

    CapturePacer::CapturePacer( const F32 targetMS, const F32 firstBudget ) noexcept
        : _targetMS( targetMS )
        , _budget( CLAMPED( firstBudget, MIN_BUDGET, MAX_BUDGET ) )
    {
    }

    void CapturePacer::frame( const F32 frameMS ) noexcept
    {
        constexpr F32 GROWTH = 1.1f;
        _frameMS = _frameMS > 0.f ? std::min( frameMS, _frameMS * GROWTH ) : frameMS;
        _frameMS = CLAMPED( _frameMS, 1.f, MAX_FRAME_MS );
    }

    F32 CapturePacer::begin( const U32 update ) noexcept
    {
        _steps[update % _steps.size()] = { ._budget = _budget, ._update = update };
        return _budget;
    }

    CapturePacer::Step* CapturePacer::find( const U32 update ) noexcept
    {
        Step& step = _steps[update % _steps.size()];
        return step._update == update ? &step : nullptr;
    }

    void CapturePacer::measured( const U32 update, const F32 totalMS, const F32 captureMS, const bool overlapped ) noexcept
    {
        Step* step = find( update );
        if ( step != nullptr && std::isfinite( totalMS ) && totalMS > 0.f && captureMS >= 0.f && captureMS <= totalMS )
        {
            step->_totalMS = totalMS;
            step->_captureMS = captureMS;
            step->_overlapped = overlapped;
            adapt( *step );
        }
    }

    void CapturePacer::completed( const U32 update, const U32 granted, const U32 wanted ) noexcept
    {
        if ( Step* step = find( update ); step != nullptr )
        {
            step->_granted = granted;
            step->_wanted = wanted;
            step->_completed = true;
            adapt( *step );
        }
    }

    void CapturePacer::adapt( Step& step ) noexcept
    {
        if ( !step._completed || step._totalMS < 0.f )
        {
            return;
        }
        step._update = U32_MAX;
        // A step that ran out of work says nothing about the budget.
        if ( step._wanted <= step._granted )
        {
            return;
        }
        const auto learn = [&step]( F32& cost, const F32 measured )
        {
            cost = step._overlapped ? std::min( measured, cost * OVERLAP_FORGET ) : measured;
        };
        learn( _otherMS, step._totalMS - step._captureMS );
        learn( _msPerUnit, std::max( step._captureMS, 0.01f ) / step._budget );

        const F32 targetMS = std::max( _targetMS, _frameMS * FRAME_SHARE );
        const F32 available = std::max( targetMS - _otherMS, 0.5f * targetMS );
        // Each dispatch has a high fixed cost, so approach the budget in steps instead of trusting the rate far from where it was measured.
        const F32 change = CLAMPED( available / ( _msPerUnit * step._budget ), 0.5f, 2.f );
        _budget = CLAMPED( step._budget * change, MIN_BUDGET, MAX_BUDGET );
    }
} // namespace Divide
