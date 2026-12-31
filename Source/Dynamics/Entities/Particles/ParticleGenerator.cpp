// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleGenerator.h"

namespace Divide
{

F32 ParticleRandom::range(const F32 min, const F32 max) noexcept
{
    const F32 unit = _stream.unit();
    return min == max ? min : std::lerp(min, max, unit);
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
