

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

        // Whole numbers at the normal rate, which must not depend on rounding
        _accumulator += _tickRate == 1.f ? _appTimeDeltaUS : to_U64( std::llround( to_D64( _appTimeDeltaUS ) * _tickRate ) );
    }

    void LoopTimingData::tickRate( const F32 rate ) noexcept
    {
        _tickRate = std::isfinite( rate ) ? std::clamp( rate, 1.f - MAX_TICK_RATE_CHANGE, 1.f + MAX_TICK_RATE_CHANGE ) : 1.f;
    }

} //namespace Divide
