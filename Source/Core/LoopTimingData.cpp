

#include "Headers/LoopTimingData.h"

namespace Divide
{
    namespace
    {
        constexpr D64 SMOOTHING_SHARE    = 1.0 / 16.0; //< Of a difference, corrected per frame
        constexpr D64 MAX_FRAME_NOISE    = 0.4;        //< Of the average frame
        constexpr D64 MAX_CLOCK_OFFSET   = 0.35;       //< Of the average frame
        constexpr D64 MIN_CLOCK_STEP     = 0.5;        //< Of the real frame
        constexpr U32 FRAMES_TO_NEW_RATE = 4u;         //< Unusual ones in a row
    } // namespace

    U64 SmoothFrameClock::advance( const U64 nowUS ) noexcept
    {
        const D64 frameUS = to_D64( nowUS - std::min( _lastUS, nowUS ) );
        _lastUS = nowUS;

        const bool isUsual = std::abs( frameUS - _averageFrameUS ) < _averageFrameUS * MAX_FRAME_NOISE;
        _unusualFrames = isUsual ? 0u : _unusualFrames + 1u;
        if ( isUsual )
        {
            _averageFrameUS = std::lerp( _averageFrameUS, frameUS, SMOOTHING_SHARE );
        }
        else if ( _averageFrameUS == 0.0 || _unusualFrames == FRAMES_TO_NEW_RATE )
        {
            _averageFrameUS = frameUS;
            _unusualFrames  = 0u;
        }

        const D64 owedUS = frameUS + _behindUS;
        D64 stepUS = owedUS;
        if ( isUsual )
        {
            const D64 maxOffsetUS = _averageFrameUS * MAX_CLOCK_OFFSET;
            stepUS = std::clamp( std::lerp( _averageFrameUS, owedUS, SMOOTHING_SHARE ),
                                 owedUS - maxOffsetUS,
                                 owedUS + maxOffsetUS );
        }
        const D64 maxStepUS = to_D64( MAX_FRAME_TIME_US );
        stepUS = frameUS < maxStepUS ? std::min( stepUS, maxStepUS ) : frameUS;
        const U64 wholeStepUS = to_U64( std::llround( std::max( stepUS, frameUS * MIN_CLOCK_STEP ) ) );
        _behindUS  = owedUS - to_D64( wholeStepUS );
        _smoothUS += wholeStepUS;
        return _smoothUS;
    }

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
