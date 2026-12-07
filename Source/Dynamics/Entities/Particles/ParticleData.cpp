// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleData.h"

namespace Divide
{

ParticleData::ParticleData(const U32 particleCount, const U32 optionsMask)
    : _particleGeometryVertices{
        {-0.5f,  0.5f, 0.0f},
        {-0.5f, -0.5f, 0.0f},
        { 0.5f,  0.5f, 0.0f},
        { 0.5f, -0.5f, 0.0f}
    },
      _particleGeometryType(PrimitiveTopology::TRIANGLE_STRIP)
{
    generateParticles(particleCount, optionsMask);
}

ParticleData::ParticleData(GFXDevice&, const U32 particleCount, const U32 optionsMask)
    : ParticleData(particleCount, optionsMask)
{
}

void ParticleData::generateParticles(const U32 particleCount, const U32 optionsMask)
{
    _totalCount = particleCount;
    _aliveCount = 0u;
    _retiredCount = 0u;
    _optionsMask = optionsMask;

    const auto channelSize = [this](const ParticleDataProperties channel)
    {
        return (_optionsMask & to_U32(channel)) != 0u ? _totalCount : 0u;
    };
    _position.resize(channelSize(ParticleDataProperties::PROPERTIES_POS));
    _previousY.resize(_position.size());
    _velocity.resize(channelSize(ParticleDataProperties::PROPERTIES_VEL));
    _acceleration.resize(channelSize(ParticleDataProperties::PROPERTIES_ACC));
    _colour.resize(channelSize(ParticleDataProperties::PROPERTIES_COLOR));
    _startColour.resize(channelSize(ParticleDataProperties::PROPERTIES_COLOR_TRANS));
    _endColour.resize(_startColour.size());
    _misc.resize(_totalCount);
    initializeRange(0u, _totalCount);
}

bool ParticleData::hasChannels(const U32 required) const noexcept
{
    const auto channelIsReady = [this, required](const ParticleDataProperties channel, const size_t count)
    {
        return (required & to_U32(channel)) == 0u || count == _totalCount;
    };
    return (_optionsMask & required) == required &&
           _misc.size() == _totalCount &&
           channelIsReady(ParticleDataProperties::PROPERTIES_POS, _position.size()) &&
           channelIsReady(ParticleDataProperties::PROPERTIES_POS, _previousY.size()) &&
           channelIsReady(ParticleDataProperties::PROPERTIES_VEL, _velocity.size()) &&
           channelIsReady(ParticleDataProperties::PROPERTIES_ACC, _acceleration.size()) &&
           channelIsReady(ParticleDataProperties::PROPERTIES_COLOR, _colour.size()) &&
           channelIsReady(ParticleDataProperties::PROPERTIES_COLOR_TRANS, _startColour.size()) &&
           channelIsReady(ParticleDataProperties::PROPERTIES_COLOR_TRANS, _endColour.size());
}

void ParticleData::initializeRange(const U32 startIndex, const U32 endIndex) noexcept
{
    const auto reset = [startIndex, endIndex](auto& channel, const auto& value)
    {
        if (!channel.empty())
        {
            eastl::fill(channel.begin() + startIndex, channel.begin() + endIndex, value);
        }
    };
    reset(_position, float4{0.f, 0.f, 0.f, 1.f});
    reset(_previousY, 0.f);
    reset(_velocity, VECTOR4_ZERO);
    reset(_acceleration, VECTOR4_ZERO);
    reset(_misc, float4{1.f, 0.f, 1.f, 0.f});
    reset(_colour, DefaultColours::WHITE);
    reset(_startColour, DefaultColours::WHITE);
    reset(_endColour, DefaultColours::WHITE);
}

void ParticleData::kill(const U32 index) noexcept
{
    if (DIVIDE_ASSERT(index < _aliveCount, "Particle kill requires a live slot"))
    {
        --_aliveCount;
        ++_retiredCount;
        if (index != _aliveCount)
        {
            swapData(index, _aliveCount);
        }
    }
}

void ParticleData::wake(const U32 index) noexcept
{
    wakeRange(index, index + 1u);
}

void ParticleData::wakeRange(const U32 startIndex, const U32 endIndex) noexcept
{
    if (DIVIDE_ASSERT(startIndex == _aliveCount && endIndex >= startIndex && endIndex <= _totalCount,
                      "Particle wake requires a range starting at the first free slot"))
    {
        _aliveCount = endIndex;
    }
}

void ParticleData::swapData(const U32 indexA, const U32 indexB) noexcept
{
    if (!_position.empty())
    {
        _position[indexA] = _position[indexB];
        _previousY[indexA] = _previousY[indexB];
    }
    if (!_velocity.empty())
    {
        _velocity[indexA] = _velocity[indexB];
    }
    if (!_acceleration.empty())
    {
        _acceleration[indexA] = _acceleration[indexB];
    }
    if (!_colour.empty())
    {
        _colour[indexA] = _colour[indexB];
    }
    if (!_startColour.empty())
    {
        _startColour[indexA] = _startColour[indexB];
        _endColour[indexA] = _endColour[indexB];
    }
    _misc[indexA] = _misc[indexB];
}

void ParticleData::setParticleGeometry(const vector<float3>& particleGeometryVertices,
                                       const vector<U32>& particleGeometryIndices,
                                       const PrimitiveTopology particleGeometryType)
{
    _particleGeometryVertices = particleGeometryVertices;
    _particleGeometryIndices = particleGeometryIndices;
    _particleGeometryType = particleGeometryType;
}

void ParticleData::setBillboarded(const bool state) noexcept
{
    _isBillboarded = state;
}

} //namespace Divide
