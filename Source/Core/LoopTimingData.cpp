

#include "Headers/LoopTimingData.h"

namespace Divide
{
    F32 LoopTimingData::alpha() const noexcept
    {
        const F32 diff = Time::MicrosecondsToMilliseconds<F32>( _accumulator ) / Time::MicrosecondsToMilliseconds<F32>( FIXED_UPDATE_RATE_US );
        return _freezeGameTime ? 1.f : CLAMPED_01( diff );
    }

    void LoopTimingData::update( const U64 elapsedTimeUSApp, const U64 fixedGameTickDurationUS ) noexcept
    {
        _updateLoops = 0u;

        _gameTimeDeltaUS = _freezeGameTime ? 0u : fixedGameTickDurationUS;
        _gameCurrentTimeUS += _gameTimeDeltaUS;

        // In case we break in the debugger
        _appTimeDeltaUS = elapsedTimeUSApp - _appCurrentTimeUS;
        _appCurrentTimeUS += _appTimeDeltaUS;
        _appTimeDeltaUS = std::min( _appTimeDeltaUS, MAX_FRAME_TIME_US);

        const D64 scaledUS = to_D64( _appTimeDeltaUS ) * _tickRate + _tickRateFractionUS;
        const D64 wholeUS  = std::floor( scaledUS );
        _tickRateFractionUS = scaledUS - wholeUS;
        _accumulator += to_U64( wholeUS );
    }

    void LoopTimingData::tickRate( const F32 rate ) noexcept
    {
        _tickRate = std::isfinite( rate ) ? std::clamp( rate, 1.f - MAX_TICK_RATE_CHANGE, 1.f + MAX_TICK_RATE_CHANGE ) : 1.f;
    }

    bool LoopTimingData::finishTick() noexcept
    {
        _accumulator -= FIXED_UPDATE_RATE_US;
        if ( ++_updateLoops < MAX_TICKS_PER_FRAME )
        {
            return true;
        }

        _accumulator = std::min( _accumulator, FIXED_UPDATE_RATE_US );
        return false;
    }

    U64 LoopTimingData::waitForNextTickUS( const U64 elapsedUS ) const noexcept
    {
        U64 waitUS = Time::SecondsToMicroseconds<U64>( 1 ) / Config::TARGET_FRAME_RATE;
        if ( !_freezeGameTime )
        {
            const D64 untilTickUS = to_D64( FIXED_UPDATE_RATE_US ) - to_D64( _accumulator ) - _tickRateFractionUS;
            waitUS = std::min( waitUS, to_U64( std::max( untilTickUS, 0.0 ) / _tickRate ) );
        }
        return waitUS > elapsedUS ? waitUS - elapsedUS : 0u;
    }

} //namespace Divide
