// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/WarmupCounters.h"
#include "Headers/WarmupRevealGate.h"

namespace Divide::Warmup
{
    Counters& GetCounters() noexcept
    {
        static Counters s_counters;
        return s_counters;
    }

    RevealGate& GetRevealGate() noexcept
    {
        static RevealGate s_gate;
        return s_gate;
    }

    void RevealGate::arm( const U64 nowUS ) noexcept
    {
        _armedUS      = nowUS;
        _quietFrames  = 0u;
        _staleContent = false;
        _waived       = false;
        _unsettled.store( false, std::memory_order_relaxed );
        _state.store( State::ARMED, std::memory_order_release );
    }

    void RevealGate::reopen() noexcept
    {
        if ( armed() )
        {
            return;
        }

        _quietFrames  = 0u;
        _staleContent = true;
        _waived       = false;
        _unsettled.store( true, std::memory_order_relaxed );
        _state.store( State::ARMED, std::memory_order_release );
    }

    bool RevealGate::endFrame( const bool sceneDrawn,
                               const bool workPending,
                               const U64 nowUS,
                               const U32 settleFrames,
                               const U64 capUS ) noexcept
    {
        if ( !armed() )
        {
            return true;
        }

        const bool unsettled = _unsettled.exchange( false, std::memory_order_relaxed ) || workPending || pendingBuilds() > 0u;
        _staleContent        = _staleContent || unsettled;

        if ( nowUS >= _armedUS && nowUS - _armedUS >= capUS )
        {
            _waived = true;
            settle();
            // This frame may already contain skipped draws. Present the next frame recorded with deferral disabled.
            return false;
        }

        if ( unsettled || !sceneDrawn )
        {
            _quietFrames = 0u;
            return false;
        }

        // The first quiet frame tells cached content to draw again; the frames after it give that content time to do so
        reviseStaleContent();
        if ( ++_quietFrames < settleFrames )
        {
            return false;
        }

        settle();
        return true;
    }

    void RevealGate::release() noexcept
    {
        if ( armed() )
        {
            settle();
        }
    }

    void RevealGate::reset() noexcept
    {
        _state.store( State::IDLE, std::memory_order_release );
        _contentRevision.store( 0u, std::memory_order_release );
        _pendingBuilds.store( 0u, std::memory_order_relaxed );
        _unsettled.store( false, std::memory_order_relaxed );
        _armedUS      = 0u;
        _quietFrames  = 0u;
        _staleContent = false;
        _waived       = false;
    }

    void RevealGate::settle() noexcept
    {
        reviseStaleContent();
        _state.store( State::SETTLED, std::memory_order_release );
    }

    void RevealGate::reviseStaleContent() noexcept
    {
        if ( _staleContent )
        {
            _staleContent = false;
            _contentRevision.fetch_add( 1u, std::memory_order_release );
        }
    }
} // namespace Divide::Warmup
