// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide::Warmup
{
    /// Holds the scene behind the splash until shader and pipeline work has settled (decision 0036).
    /// While it is armed, a backend may skip draws whose pipeline is still being built, and content that
    /// outlives a frame stays provisional. Events may come from any thread; arm(), endFrame(), release()
    /// and reset() belong to the main thread.
    class RevealGate
    {
    public:
        enum class State : U8
        {
            /// No splash is up: nothing may be skipped
            IDLE = 0u,
            /// The splash covers the scene
            ARMED,
            /// The scene may be revealed. Nothing may be skipped from here on.
            SETTLED
        };

        /// The splash appeared. Restarts the wait; the content revision keeps counting.
        void arm( const U64 nowUS ) noexcept
        {
            _armedUS = nowUS;
            _quietFrames = 0u;
            _staleContent = false;
            _waived = false;
            _unsettled.store( false, std::memory_order_relaxed );
            _state.store( State::ARMED, std::memory_order_release );
        }

        /// True while draws may be skipped and cached content must be treated as incomplete
        [[nodiscard]] bool armed() const noexcept
        {
            return _state.load( std::memory_order_acquire ) == State::ARMED;
        }

        /// Reopen a settled gate without moving the splash-session deadline
        void reopen() noexcept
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

        /// This frame is incomplete: a draw was skipped, or a visible node waits for its shader program
        void noteUnsettled() noexcept
        {
            _unsettled.store( true, std::memory_order_relaxed );
        }

        void buildStarted() noexcept
        {
            _pendingBuilds.fetch_add( 1u, std::memory_order_relaxed );
        }

        void buildFinished() noexcept
        {
            _pendingBuilds.fetch_sub( 1u, std::memory_order_relaxed );
        }

        [[nodiscard]] U32 pendingBuilds() const noexcept
        {
            return _pendingBuilds.load( std::memory_order_relaxed );
        }

        /// Call once per frame after its commands were submitted. Returns true once the scene may be revealed.
        /// `sceneDrawn`: the frame drew the scene. `workPending`: shader work the frame's events do not cover is queued.
        /// After `capUS` since arm() the gate settles whatever is pending.
        bool endFrame( const bool sceneDrawn, const bool workPending, const U64 nowUS, const U32 settleFrames, const U64 capUS ) noexcept
        {
            if ( !armed() )
            {
                return true;
            }

            const bool unsettled = _unsettled.exchange( false, std::memory_order_relaxed ) || workPending || pendingBuilds() > 0u;
            _staleContent = _staleContent || unsettled;

            if ( nowUS >= _armedUS && nowUS - _armedUS >= capUS )
            {
                _waived = true;
                settle();
                return true;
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

        /// The splash is gone, whatever the gate decided: nothing may be skipped any more
        void release() noexcept
        {
            if ( armed() )
            {
                settle();
            }
        }

        [[nodiscard]] bool settled() const noexcept
        {
            return _state.load( std::memory_order_acquire ) != State::ARMED;
        }

        /// The cap ended the wait with work still pending
        [[nodiscard]] bool waived() const noexcept
        {
            return _waived;
        }

        /// Advances when frames with skipped draws are over. Content cached across frames is drawn again when it changes.
        [[nodiscard]] U32 contentRevision() const noexcept
        {
            return _contentRevision.load( std::memory_order_acquire );
        }

        /// Start-up and tests only
        void reset() noexcept
        {
            _state.store( State::IDLE, std::memory_order_release );
            _contentRevision.store( 0u, std::memory_order_release );
            _pendingBuilds.store( 0u, std::memory_order_relaxed );
            _unsettled.store( false, std::memory_order_relaxed );
            _armedUS = 0u;
            _quietFrames = 0u;
            _staleContent = false;
            _waived = false;
        }

    private:
        void settle() noexcept
        {
            reviseStaleContent();
            _state.store( State::SETTLED, std::memory_order_release );
        }

        void reviseStaleContent() noexcept
        {
            if ( _staleContent )
            {
                _staleContent = false;
                _contentRevision.fetch_add( 1u, std::memory_order_release );
            }
        }

        U64 _armedUS{ 0u };
        std::atomic<U32> _contentRevision{ 0u };
        std::atomic<U32> _pendingBuilds{ 0u };
        U32 _quietFrames{ 0u };
        std::atomic<State> _state{ State::IDLE };
        std::atomic<bool> _unsettled{ false };
        /// A frame was incomplete since the content revision last advanced
        bool _staleContent{ false };
        bool _waived{ false };
    };

    [[nodiscard]] RevealGate& GetRevealGate() noexcept;
} // namespace Divide::Warmup
