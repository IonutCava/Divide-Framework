// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MainThreadTimings.h"

#include "Platform/Headers/PlatformRuntime.h"

#include <SDL3/SDL_timer.h>

namespace Divide::Time
{

void MainThreadTimings::History::add( const F32 sampleMS ) noexcept
{
    _samplesMS[_next] = sampleMS;
    _next             = ( _next + 1u ) % to_U32( _samplesMS.size() );
    _count            = std::min( _count + 1u, to_U32( _samplesMS.size() ) );
}

MainThreadTimings::Summary MainThreadTimings::History::summarise() const noexcept
{
    if ( _count == 0u )
    {
        return {};
    }

    std::array<F32, Config::Profile::MAIN_THREAD_HISTORY_FRAMES> sorted = _samplesMS;
    const auto end = sorted.begin() + _count;
    std::sort( sorted.begin(), end );
    const U32 p99Rank = ( _count * 99u + 99u ) / 100u;
    return { ._medianMS = sorted[_count / 2u], ._p99MS = sorted[p99Rank - 1u] };
}

void MainThreadTimings::beginFrame( const U64 nowNS ) noexcept
{
    if ( _frameStartNS != 0u )
    {
        enterPhase( MainThreadPhase::OTHER, nowNS );
        for ( U8 i = 0u; i < to_base( MainThreadPhase::COUNT ); ++i )
        {
            _phaseHistory[i].add( NanosecondsToMilliseconds<F32>( _framePhaseNS[i] ) );
        }
        _frameHistory.add( NanosecondsToMilliseconds<F32>( nowNS - _frameStartNS ) );
    }

    _framePhaseNS.fill( 0u );
    _frameStartNS = nowNS;
    _phaseStartNS = nowNS;
    _phase        = MainThreadPhase::OTHER;
}

MainThreadPhase MainThreadTimings::enterPhase( const MainThreadPhase phase, const U64 nowNS ) noexcept
{
    _framePhaseNS[to_base( _phase )] += nowNS - _phaseStartNS;
    _phaseStartNS = nowNS;
    return std::exchange( _phase, phase );
}

void MainThreadTimings::inputRead( const U64 nowNS ) noexcept
{
    _lastInputReadNS = nowNS;
}

void MainThreadTimings::inputUsed() noexcept
{
    _usedInputReadNS = _lastInputReadNS;
}

void MainThreadTimings::frameDrawn( const U64 frameNumber ) noexcept
{
    _frameInputs[frameNumber % _frameInputs.size()] = { ._frameNumber = frameNumber, ._readNS = _usedInputReadNS };
}

void MainThreadTimings::gpuFinished( const U64 frameNumber, const U64 finishedNS ) noexcept
{
    FrameInput& input = _frameInputs[frameNumber % _frameInputs.size()];
    if ( input._frameNumber != frameNumber || input._readNS == 0u || finishedNS < input._readNS )
    {
        return;
    }

    _inputAgeHistory.add( NanosecondsToMilliseconds<F32>( finishedNS - input._readNS ) );
    input._readNS = 0u;
}

MainThreadTimings::Report MainThreadTimings::report() const noexcept
{
    Report ret{};
    for ( U8 i = 0u; i < to_base( MainThreadPhase::COUNT ); ++i )
    {
        ret._phases[i] = _phaseHistory[i].summarise();
    }
    ret._frame         = _frameHistory.summarise();
    ret._inputAge      = _inputAgeHistory.summarise();
    ret._frameCount    = _frameHistory._count;
    ret._inputAgeCount = _inputAgeHistory._count;
    return ret;
}

ScopedMainThreadPhase::ScopedMainThreadPhase( MainThreadTimings& timings, const MainThreadPhase phase ) noexcept
    : _timings( timings )
{
    DIVIDE_ASSERT( Runtime::isMainThread() );
    _outerPhase = _timings.enterPhase( phase, SDL_GetTicksNS() );
}

ScopedMainThreadPhase::~ScopedMainThreadPhase()
{
    _timings.enterPhase( _outerPhase, SDL_GetTicksNS() );
}

} // namespace Divide::Time
