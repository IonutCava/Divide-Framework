// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide::Warmup
{
    /// Wireframe is the derived debug variant built next to a triangle pipeline, counted apart from the recorded kinds.
    /// A material whose own fill mode is wireframe has an ordinary graphics pipeline.
    enum class PipelineKind : U8
    {
        GRAPHICS = 0u,
        WIREFRAME,
        COMPUTE,
        COUNT
    };

    [[nodiscard]] constexpr PipelineKind ClassifyPipeline( const bool isCompute, const bool isDerivedWireframeVariant ) noexcept
    {
        if ( isCompute )
        {
            return PipelineKind::COMPUTE;
        }

        return isDerivedWireframeVariant ? PipelineKind::WIREFRAME : PipelineKind::GRAPHICS;
    }

    struct PipelineTotals
    {
        U64 _hitUS{ 0u };
        U64 _missUS{ 0u };
        U32 _hits{ 0u };
        U32 _misses{ 0u };
    };

    struct Totals
    {
        std::array<PipelineTotals, to_base( PipelineKind::COUNT )> _pipelines{};
        U32 _programs{ 0u };

        [[nodiscard]] const PipelineTotals& pipelines( const PipelineKind kind ) const noexcept
        {
            return _pipelines[to_base( kind )];
        }

        /// Graphics and compute pipelines: the ones a warm-up record covers. Wireframe pipelines are excluded.
        [[nodiscard]] PipelineTotals recordedKinds() const noexcept
        {
            const PipelineTotals& graphics = pipelines( PipelineKind::GRAPHICS );
            const PipelineTotals& compute = pipelines( PipelineKind::COMPUTE );
            return PipelineTotals{ ._hitUS = graphics._hitUS + compute._hitUS,
                                   ._missUS = graphics._missUS + compute._missUS,
                                   ._hits = graphics._hits + compute._hits,
                                   ._misses = graphics._misses + compute._misses };
        }
    };

    struct Report
    {
        Totals _preReveal{};
        Totals _postReveal{};
        U64 _revealWaitUS{ 0u };
        /// The longest time between two main loop iterations after the reveal
        U64 _postRevealMaxFrameGapUS{ 0u };
        bool _revealed{ false };
    };

    /// Shader program loads and pipeline creations, on the render thread or behind the splash on workers, split at the splash reveal.
    /// Events cost one relaxed atomic add and may come from any thread. reset() is for start-up and tests only.
    class Counters
    {
    public:
        void programLoaded() noexcept
        {
            _programs.fetch_add( 1u, std::memory_order_relaxed );
        }

        void pipelineCreated( const PipelineKind kind, const bool servedByCache, const U64 elapsedUS ) noexcept
        {
            Atomic& pipelines = _pipelines[to_base( kind )];
            if ( servedByCache )
            {
                pipelines._hits.fetch_add( 1u, std::memory_order_relaxed );
                pipelines._hitUS.fetch_add( elapsedUS, std::memory_order_relaxed );
            }
            else
            {
                pipelines._misses.fetch_add( 1u, std::memory_order_relaxed );
                pipelines._missUS.fetch_add( elapsedUS, std::memory_order_relaxed );
            }
        }

        void splashShown( const U64 nowUS ) noexcept
        {
            _splashShownUS = nowUS;
        }

        /// Main thread, once per main loop iteration: keeps the longest gap between iterations after the reveal
        void frameStarted( const U64 nowUS ) noexcept
        {
            if ( !_revealed.load( std::memory_order_acquire ) || _frameGapClosed.load( std::memory_order_acquire ) )
            {
                return;
            }

            if ( nowUS > _lastFrameUS )
            {
                _postRevealMaxFrameGapUS.store( std::max( _postRevealMaxFrameGapUS.load( std::memory_order_relaxed ), nowUS - _lastFrameUS ),
                                                std::memory_order_relaxed );
            }
            _lastFrameUS = nowUS;
        }

        /// Stops tracking frame gaps, so that a smoke run's closing image capture is not reported as a stall
        void closeFrameGapWindow( const U64 nowUS ) noexcept
        {
            frameStarted( nowUS );
            _frameGapClosed.store( true, std::memory_order_release );
        }

        /// Everything counted from here on is "post reveal". Only the first call per run counts.
        void splashRevealed( const U64 nowUS ) noexcept
        {
            if ( _revealed.load( std::memory_order_acquire ) )
            {
                return;
            }

            _lastFrameUS = nowUS;
            _baseline = load();
            _revealWaitUS = nowUS > _splashShownUS ? nowUS - _splashShownUS : 0u;
            _revealed.store( true, std::memory_order_release );
        }

        [[nodiscard]] Report report() const noexcept
        {
            Report result{};
            const Totals totals = load();
            if ( !_revealed.load( std::memory_order_acquire ) )
            {
                result._preReveal = totals;
                return result;
            }

            result._revealed = true;
            result._revealWaitUS = _revealWaitUS;
            result._postRevealMaxFrameGapUS = _postRevealMaxFrameGapUS.load( std::memory_order_relaxed );
            result._preReveal = _baseline;
            result._postReveal._programs = totals._programs - _baseline._programs;
            for ( size_t i = 0u; i < totals._pipelines.size(); ++i )
            {
                result._postReveal._pipelines[i] = PipelineTotals{ ._hitUS = totals._pipelines[i]._hitUS - _baseline._pipelines[i]._hitUS,
                                                                   ._missUS = totals._pipelines[i]._missUS - _baseline._pipelines[i]._missUS,
                                                                   ._hits = totals._pipelines[i]._hits - _baseline._pipelines[i]._hits,
                                                                   ._misses = totals._pipelines[i]._misses - _baseline._pipelines[i]._misses };
            }
            return result;
        }

        void reset() noexcept
        {
            _revealed.store( false, std::memory_order_release );
            _programs.store( 0u, std::memory_order_relaxed );
            for ( Atomic& pipelines : _pipelines )
            {
                pipelines._hitUS.store( 0u, std::memory_order_relaxed );
                pipelines._missUS.store( 0u, std::memory_order_relaxed );
                pipelines._hits.store( 0u, std::memory_order_relaxed );
                pipelines._misses.store( 0u, std::memory_order_relaxed );
            }
            _baseline = {};
            _splashShownUS = 0u;
            _revealWaitUS = 0u;
            _lastFrameUS = 0u;
            _postRevealMaxFrameGapUS.store( 0u, std::memory_order_relaxed );
            _frameGapClosed.store( false, std::memory_order_release );
        }

    private:
        struct Atomic
        {
            std::atomic<U64> _hitUS{ 0u };
            std::atomic<U64> _missUS{ 0u };
            std::atomic<U32> _hits{ 0u };
            std::atomic<U32> _misses{ 0u };
        };

        [[nodiscard]] Totals load() const noexcept
        {
            Totals totals{};
            totals._programs = _programs.load( std::memory_order_relaxed );
            for ( size_t i = 0u; i < _pipelines.size(); ++i )
            {
                totals._pipelines[i] = PipelineTotals{ ._hitUS = _pipelines[i]._hitUS.load( std::memory_order_relaxed ),
                                                       ._missUS = _pipelines[i]._missUS.load( std::memory_order_relaxed ),
                                                       ._hits = _pipelines[i]._hits.load( std::memory_order_relaxed ),
                                                       ._misses = _pipelines[i]._misses.load( std::memory_order_relaxed ) };
            }
            return totals;
        }

        std::array<Atomic, to_base( PipelineKind::COUNT )> _pipelines{};
        /// Written by splashRevealed() before _revealed is published; read only after _revealed is seen
        Totals _baseline{};
        U64 _splashShownUS{ 0u };
        U64 _revealWaitUS{ 0u };
        U64 _lastFrameUS{ 0u };
        std::atomic<U64> _postRevealMaxFrameGapUS{ 0u };
        std::atomic<U32> _programs{ 0u };
        std::atomic<bool> _revealed{ false };
        std::atomic<bool> _frameGapClosed{ false };
    };

    [[nodiscard]] Counters& GetCounters() noexcept;

    /// Writes the one-line `WARMUP` record into the buffer and returns it, without allocating.
    /// The leading fields count graphics and compute pipelines; wireframe pipelines follow separately.
    /// The last field is the longest gap between two main loop iterations after the reveal.
    [[nodiscard]] inline std::string_view FormatReport( const Report& report, const std::span<char> buffer ) noexcept
    {
        if ( buffer.empty() )
        {
            return {};
        }

        const auto toMS = []( const U64 microseconds ) noexcept
        {
            return to_D64( microseconds ) / 1000.0;
        };

        const PipelineTotals post = report._postReveal.recordedKinds();
        const PipelineTotals pre = report._preReveal.recordedKinds();
        const PipelineTotals& postCompute = report._postReveal.pipelines( PipelineKind::COMPUTE );
        const PipelineTotals& postWireframe = report._postReveal.pipelines( PipelineKind::WIREFRAME );
        const PipelineTotals& preWireframe = report._preReveal.pipelines( PipelineKind::WIREFRAME );

        constexpr char FORMAT[] =
            "WARMUP postRevealPrograms=%u postRevealPsoHit=%u postRevealPsoMiss=%u"
            " postRevealPsoMissMS=%.1f revealWaitMS=%.1f revealed=%u"
            " postRevealPsoHitMS=%.1f postRevealComputePsoHit=%u"
            " postRevealComputePsoMiss=%u postRevealWireframePsoHit=%u"
            " postRevealWireframePsoMiss=%u postRevealWireframePsoMissMS=%.1f"
            " preRevealPrograms=%u preRevealPsoHit=%u preRevealPsoMiss=%u"
            " preRevealPsoMissMS=%.1f preRevealWireframePsoHit=%u"
            " preRevealWireframePsoMiss=%u postRevealMaxFrameGapMS=%.1f";
        const int written = std::snprintf( buffer.data(),                               //buffer
                                           buffer.size(),                               //size
                                           FORMAT,                                      //format
                                           report._postReveal._programs,                //postRevealPrograms
                                           post._hits,                                  //postRevealPsoHit
                                           post._misses,                                //postRevealPsoMiss
                                           toMS( post._missUS ),                        //postRevealPsoMissMS
                                           toMS( report._revealWaitUS ),                //revealWaitMS
                                           report._revealed ? 1u : 0u,                  //revealed
                                           toMS( post._hitUS ),                         //postRevealPsoHitMS
                                           postCompute._hits,                           //postRevealComputePsoHit
                                           postCompute._misses,                         //postRevealComputePsoMiss
                                           postWireframe._hits,                         //postRevealWireframePsoHit
                                           postWireframe._misses,                       //postRevealWireframePsoMiss
                                           toMS( postWireframe._missUS ),               //postRevealWireframePsoMissMS
                                           report._preReveal._programs,                 //preRevealPrograms
                                           pre._hits,                                   //preRevealPsoHit
                                           pre._misses,                                 //preRevealPsoMiss
                                           toMS( pre._missUS ),                         //preRevealPsoMissMS
                                           preWireframe._hits,                          //preRevealWireframePsoHit
                                           preWireframe._misses,                        //preRevealWireframePsoMiss
                                           toMS( report._postRevealMaxFrameGapUS ) );   //postRevealMaxFrameGapMS
        if ( written < 0 )
        {
            buffer[0] = '\0';
            return {};
        }

        return std::string_view{ buffer.data(), std::min( to_size( written ), buffer.size() - 1u ) };
    }
} // namespace Divide::Warmup
