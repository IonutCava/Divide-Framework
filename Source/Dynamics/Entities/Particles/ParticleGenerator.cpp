// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleGenerator.h"

namespace Divide
{

F32 ParticleRandom::range(const F32 min, const F32 max) noexcept
{
    _state += 0x9E3779B97F4A7C15ull;
    if (min == max)
    {
        return min;
    }

    // SplitMix64. The high 24 bits map exactly to a unit interval in F32.
    U64 bits = _state;
    bits = (bits ^ (bits >> 30u)) * 0xBF58476D1CE4E5B9ull;
    bits = (bits ^ (bits >> 27u)) * 0x94D049BB133111EBull;
    bits ^= bits >> 31u;
    return std::lerp(min, max, to_F32(bits >> 40u) * (1.f / 16777216.f));
}

float3 ParticleRandom::range(const float3& min, const float3& max) noexcept
{
    return {range(min.x, max.x), range(min.y, max.y), range(min.z, max.z)};
}

FColour4 ParticleRandom::range(const FColour4& min, const FColour4& max) noexcept
{
    return {range(min.r, max.r), range(min.g, max.g), range(min.b, max.b), range(min.a, max.a)};
}

ParticleRandom ParticleSpawnSampler::random(const U32 index) const noexcept
{
    const U64 sequence = _firstSequence + (index - _startIndex);
    const U64 sourceStream = (to_U64(_seed) << 32u) | _stream;
    return ParticleRandom(sequence * 0xD1342543DE82EF95ull ^ sourceStream);
}

} //namespace Divide
