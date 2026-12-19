// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_WARMUP_REVEAL_GATE_H_
#define DVD_WARMUP_REVEAL_GATE_H_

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
        void arm( U64 nowUS ) noexcept;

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

        /// Evaluate the last executed frame before selecting the next frame for presentation.
        /// `sceneDrawn`: the frame drew the scene. `workPending`: shader work the frame's events do not cover is queued.
        /// After `capUS` since arm() the gate settles whatever is pending.
        [[nodiscard]] bool endFrame( bool sceneDrawn, bool workPending, U64 nowUS, U32 settleFrames, U64 capUS ) noexcept;

        /// The splash is gone, whatever the gate decided: nothing may be skipped any more
        void release() noexcept;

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
        void reset() noexcept;

    private:
        void settle() noexcept;

        void reviseStaleContent() noexcept;

        U64                _armedUS{ 0u };
        std::atomic<U32>   _contentRevision{ 0u };
        std::atomic<U32>   _pendingBuilds{ 0u };
        U32                _quietFrames{ 0u };
        std::atomic<State> _state{ State::IDLE };
        std::atomic<bool>  _unsettled{ false };
        /// A frame was incomplete since the content revision last advanced
        bool _staleContent{ false };
        bool _waived{ false };
    };

    [[nodiscard]] RevealGate& GetRevealGate() noexcept;
} // namespace Divide::Warmup

#endif // DVD_WARMUP_REVEAL_GATE_H_
