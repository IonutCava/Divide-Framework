// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_GPU_CLOCK_H_
#define DVD_GPU_CLOCK_H_

#include <SDL3/SDL_timer.h>

namespace Divide
{

/// Places GPU timestamps on the CPU's SDL_GetTicksNS() clock.
class GPUClock
{
  public:
    /// The two clocks drift apart slowly, so the offset between them is measured again after this many frames.
    static constexpr U64 REFRESH_INTERVAL_FRAMES = 64u;
    /// Slow or paused frames measure it again after this much CPU time instead.
    static constexpr U64 REFRESH_INTERVAL_NS = 2'000'000'000u;

    /// A GPU clock reading and the CPU time it was taken at
    struct Reading
    {
        U64 _gpuTicks{ 0u };
        U64 _cpuNS{ 0u };
    };

    /// Zero valid bits means the device has no usable timestamps.
    void setup( const U32 validBits, const F32 periodNS ) noexcept
    {
        _validBits     = validBits;
        _periodNS      = periodNS;
        _maxDistanceNS = MaxDistanceNS( validBits, periodNS );
        _hasReading    = false;
    }

    /// readTicks( U64& ticksOut ) reads the current GPU time and returns false if it cannot.
    /// readCPUNS() reads the CPU clock.
    template<typename ReadTicks, typename ReadCPUNS = decltype( &SDL_GetTicksNS )>
    void refresh( const U64 frameNumber, ReadTicks&& readTicks, ReadCPUNS&& readCPUNS = &SDL_GetTicksNS )
    {
        if ( _validBits == 0u )
        {
            return;
        }

        if ( _hasReading )
        {
            const U64 ageNS = readCPUNS() - _reading._cpuNS;
            // New timestamps are too far from this reading, even if the GPU clock cannot be read again now
            _hasReading = to_D64( ageNS ) <= _maxDistanceNS;
            if ( _hasReading && ageNS < REFRESH_INTERVAL_NS && frameNumber - _readingFrame < REFRESH_INTERVAL_FRAMES )
            {
                return;
            }
        }

        // The GPU clock is read somewhere between the two CPU times. The shortest interval gives the best estimate.
        constexpr U8 attempts = 4u;
        U64 bestIntervalNS = U64_MAX;
        for ( U8 i = 0u; i < attempts; ++i )
        {
            U64 ticks = 0u;
            const U64 beforeNS = readCPUNS();
            if ( !readTicks( ticks ) )
            {
                return;
            }
            const U64 intervalNS = readCPUNS() - beforeNS;
            if ( intervalNS < bestIntervalNS )
            {
                bestIntervalNS = intervalNS;
                _reading       = { ._gpuTicks = ticks, ._cpuNS = beforeNS + intervalNS / 2u };
            }
        }
        _hasReading   = true;
        _readingFrame = frameNumber;
    }

    /// Call after refresh(). earliestNS is a CPU time before the GPU wrote the timestamp.
    /// Returns zero if the GPU clock is unknown or the counter may have wrapped too far to tell when the timestamp was written.
    [[nodiscard]] U64 toCPUTimeNS( const U64 gpuTicks, const U64 earliestNS ) const noexcept
    {
        if ( !_hasReading || ( earliestNS < _reading._cpuNS && to_D64( _reading._cpuNS - earliestNS ) > _maxDistanceNS ) )
        {
            return 0u;
        }
        return ToCPUTimeNS( _reading, gpuTicks, _validBits, _periodNS );
    }

    /// The timestamp may be from before or after the reading, and the GPU counter may have wrapped in between.
    /// Only correct for timestamps less than half the counter's range away from the reading.
    [[nodiscard]] static constexpr U64 ToCPUTimeNS( const Reading& reading, const U64 gpuTicks, const U32 validBits, const F32 periodNS ) noexcept
    {
        const U64 mask       = validBits >= 64u ? U64_MAX : ( 1ull << validBits ) - 1ull;
        const U64 ticksAfter = ( gpuTicks - reading._gpuTicks ) & mask;
        const U64 ticksPrior = ( reading._gpuTicks - gpuTicks ) & mask;
        return ticksAfter <= ticksPrior ? reading._cpuNS + to_U64( to_D64( ticksAfter ) * to_D64( periodNS ) )
                                        : reading._cpuNS - to_U64( to_D64( ticksPrior ) * to_D64( periodNS ) );
    }

    /// A quarter of the counter's range: half of what ToCPUTimeNS() can place, which leaves room for clock drift.
    [[nodiscard]] static D64 MaxDistanceNS( const U32 validBits, const F32 periodNS ) noexcept
    {
        return std::ldexp( to_D64( periodNS ), to_I32( validBits ) - 2 );
    }

  private:
    Reading _reading{};
    U64 _readingFrame{ 0u };
    D64 _maxDistanceNS{ 0.0 };
    U32 _validBits{ 0u };
    F32 _periodNS{ 0.f };
    bool _hasReading{ false };
};

} // namespace Divide

#endif // DVD_GPU_CLOCK_H_
