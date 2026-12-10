// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCENE_LOAD_STATE_H_
#define DVD_SCENE_LOAD_STATE_H_

namespace Divide
{
    /// Lifecycle of one asynchronous scene load. The main thread requests it and consumes the result;
    /// a loader thread reports completion. See docs/architecture/scene-loading.md#asynchronous-scene-loading.
    enum class SceneLoadPhase : U8
    {
        IDLE = 0u,
        LOADING,
        SUCCEEDED,
        FAILED,
        COUNT
    };

    class SceneLoadState
    {
      public:
        /// Main thread. IDLE -> LOADING. Returns false while a previous load is running or has not been consumed.
        [[nodiscard]] bool begin() noexcept
        {
            U8 expected = to_base( SceneLoadPhase::IDLE );
            if ( !_phase.compare_exchange_strong( expected, to_base( SceneLoadPhase::LOADING ), std::memory_order_acq_rel ) )
            {
                return false;
            }
            _cancelRequested.store( false, std::memory_order_relaxed );
            return true;
        }

        /// Loader thread. LOADING -> SUCCEEDED or FAILED. Ignored in any other phase so a duplicate report cannot flip a result.
        void finish( const bool success ) noexcept
        {
            U8 expected = to_base( SceneLoadPhase::LOADING );
            _phase.compare_exchange_strong( expected,
                                            to_base( success ? SceneLoadPhase::SUCCEEDED : SceneLoadPhase::FAILED ),
                                            std::memory_order_acq_rel );
        }

        /// Main thread. SUCCEEDED or FAILED -> IDLE. Returns the outcome, or nothing while the load is still running or idle.
        [[nodiscard]] std::optional<bool> consume() noexcept
        {
            U8 phase = _phase.load( std::memory_order_acquire );
            while ( phase == to_base( SceneLoadPhase::SUCCEEDED ) || phase == to_base( SceneLoadPhase::FAILED ) )
            {
                if ( _phase.compare_exchange_weak( phase, to_base( SceneLoadPhase::IDLE ), std::memory_order_acq_rel ) )
                {
                    return phase == to_base( SceneLoadPhase::SUCCEEDED );
                }
            }
            return std::nullopt;
        }

        /// Ask a load that has not started its work yet to give up. A load that is already running cannot be interrupted.
        void requestCancel() noexcept
        {
            _cancelRequested.store( true, std::memory_order_release );
        }

        [[nodiscard]] bool cancelRequested() const noexcept
        {
            return _cancelRequested.load( std::memory_order_acquire );
        }

        [[nodiscard]] SceneLoadPhase phase() const noexcept
        {
            return static_cast<SceneLoadPhase>(_phase.load( std::memory_order_acquire ));
        }

        /// A load has been requested and its result has not been consumed yet.
        [[nodiscard]] bool inFlight() const noexcept
        {
            return phase() != SceneLoadPhase::IDLE;
        }

        /// The loader thread has reported its result and the main thread has not consumed it yet.
        [[nodiscard]] bool finished() const noexcept
        {
            const SceneLoadPhase current = phase();
            return current == SceneLoadPhase::SUCCEEDED || current == SceneLoadPhase::FAILED;
        }

      private:
        std::atomic<U8> _phase{ to_base( SceneLoadPhase::IDLE ) };
        std::atomic_bool _cancelRequested{ false };
    };
} // namespace Divide

#endif // DVD_SCENE_LOAD_STATE_H_
