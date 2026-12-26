// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleSource.h"

namespace Divide
{
namespace
{
    [[nodiscard]] constexpr U64 SaturatingAdd(const U64 lhs, const U64 rhs) noexcept
    {
        return lhs + std::min(rhs, U64_MAX - lhs);
    }
}

ParticleSource::ParticleSource(const F32 emitRate) noexcept
{
    updateEmitRate(emitRate);
}

ParticleSource::ParticleSource(GFXDevice&, const F32 emitRate) noexcept
    : ParticleSource(emitRate)
{
}

void ParticleSource::addGenerator(const std::shared_ptr<const ParticleGenerator>& generator)
{
    if (DIVIDE_ASSERT(generator != nullptr, "Particle generator is null"))
    {
        _particleGenerators.push_back(generator);
        _requiredChannels |= generator->requiredChannels();
    }
}

void ParticleSource::updateEmitRate(const F32 emitRate) noexcept
{
    if (DIVIDE_ASSERT(std::isfinite(emitRate) && emitRate >= 0.f, "Particle emission rate must be finite and nonnegative"))
    {
        _emitRate = emitRate;
    }
}

void ParticleSource::setBurst(const U32 count, const U64 periodUS, const U64 delayUS) noexcept
{
    _burstCount = count;
    _burstPeriodUS = periodUS;
    _untilBurstUS = delayUS;
}

void ParticleSource::queueBurst( const U32 count ) noexcept
{
    _queuedBurstCount = SaturatingAdd( _queuedBurstCount, count );
}

void ParticleSource::setParticleSize(const F32 minSize, const F32 maxSize) noexcept
{
    if (DIVIDE_ASSERT(std::isfinite(minSize) && minSize > 0.f && std::isfinite(maxSize) && maxSize >= minSize,
                      "Particle size must be finite, positive and ordered"))
    {
        _minSize = minSize;
        _maxSize = maxSize;
    }
}

void ParticleSource::updateTransform(const float3& position, const quatf& orientation, const float3& scale) noexcept
{
    _position = position;
    _orientation = orientation;
    _scale = scale;
}

bool ParticleSource::attach() noexcept
{
    if (_attached)
    {
        return false;
    }
    _attached = true;
    return true;
}

void ParticleSource::detach() noexcept
{
    cancelQueuedBurst();
    _attached = false;
    _emissionRemainder = 0.0;
}

void ParticleSource::emit(const U64 deltaTimeUS, const std::shared_ptr<ParticleData>& p)
{
    if (DIVIDE_ASSERT(p != nullptr, "Particle data is null"))
    {
        emit(deltaTimeUS, *p);
    }
}

void ParticleSource::emit(const U64 deltaTimeUS, ParticleData& data)
{
    if (deltaTimeUS == 0u ||
        !DIVIDE_ASSERT((data.optionsMask() & _requiredChannels) == _requiredChannels, "Particle source is missing channels"))
    {
        return;
    }

    constexpr D64 microsecondsPerSecond = Time::SecondsToMicroseconds<D64>(1);
    const D64 accrued = to_D64(deltaTimeUS) * _emitRate + _emissionRemainder;
    const D64 whole = std::floor(accrued / microsecondsPerSecond);
    _emissionRemainder = std::fmod(accrued, microsecondsPerSecond);
    U64 requested = whole >= to_D64(U64_MAX) ? U64_MAX : to_U64(whole);

    if (_burstCount > 0u)
    {
        if (deltaTimeUS < _untilBurstUS)
        {
            _untilBurstUS -= deltaTimeUS;
        }
        else
        {
            requested = SaturatingAdd(requested, _burstCount);
            if (_burstPeriodUS == 0u)
            {
                _burstCount = 0u;
            }
            else
            {
                const U64 sinceFirstBurstUS = deltaTimeUS - _untilBurstUS;
                const U64 additionalBursts = sinceFirstBurstUS / _burstPeriodUS;
                const U64 additionalParticles = additionalBursts > U64_MAX / _burstCount ? U64_MAX : additionalBursts * _burstCount;
                requested = SaturatingAdd(requested, additionalParticles);
                _untilBurstUS = _burstPeriodUS - sinceFirstBurstUS % _burstPeriodUS;
            }
        }
    }

    requested = SaturatingAdd( requested, std::exchange( _queuedBurstCount, 0u ) );

    const U32 startIndex = data.aliveCount();
    const U32 count = to_U32(std::min(requested, to_U64(data.totalCount() - startIndex)));
    _droppedCount = SaturatingAdd(_droppedCount, requested - count);
    if (count == 0u)
    {
        return;
    }

    const U32 endIndex = startIndex + count;
    data.initializeRange(startIndex, endIndex);

    ParticleSpawnSampler sampler{_emittedCount, startIndex, _seed, 0u};
    for (const auto& generator : _particleGenerators)
    {
        ++sampler._stream;
        generator->generate(sampler, deltaTimeUS, data, startIndex, endIndex);
    }

    sampler._stream = 0u;
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        float4& position = data._position[i];
        position.xyz = _position + _orientation * (position.xyz * _scale);
        position.w = sampler.random(i).range(_minSize, _maxSize);
        data._previousY[i] = position.y;
    }
    if (!data._velocity.empty())
    {
        for (U32 i = startIndex; i < endIndex; ++i)
        {
            float4& velocity = data._velocity[i];
            velocity.xyz = _orientation * velocity.xyz;
        }
    }
    data.wakeRange(startIndex, endIndex);
    _emittedCount += count;
}

} //namespace Divide
