/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_PARTICLE_SOURCE_H_
#define DVD_PARTICLE_SOURCE_H_

#include "ParticleGenerator.h"

namespace Divide
{

class ParticleSource : public NonCopyable
{
  public:
    explicit ParticleSource(F32 emitRate = 0.f) noexcept;
    explicit ParticleSource(GFXDevice& context, F32 emitRate = 0.f) noexcept;
    virtual ~ParticleSource() = default;

    virtual void emit(U64 deltaTimeUS, const std::shared_ptr<ParticleData>& p);
    virtual void emit(U64 deltaTimeUS, ParticleData& data);

    void addGenerator(const std::shared_ptr<const ParticleGenerator>& generator);
    void updateEmitRate(F32 emitRate) noexcept;
    void setSeed(U32 seed) noexcept { _seed = seed; }
    void setBurst(U32 count, U64 periodUS, U64 delayUS = 0u) noexcept;
    /// Accumulate extra particles for the next nonzero step without changing the burst schedule.
    void queueBurst( U32 count ) noexcept;
    void cancelQueuedBurst() noexcept
    {
        _queuedBurstCount = 0u;
    }
    void setParticleSize(F32 minSize, F32 maxSize) noexcept;
    void updateTransform(const float3& position, const quatf& orientation, const float3& scale = VECTOR3_UNIT) noexcept;

    [[nodiscard]] F32 emitRate() const noexcept { return _emitRate; }
    [[nodiscard]] U64 emittedCount() const noexcept { return _emittedCount; }
    [[nodiscard]] U64 droppedCount() const noexcept { return _droppedCount; }
    [[nodiscard]] U32 requiredChannels() const noexcept { return _requiredChannels; }
    [[nodiscard]] bool attach() noexcept;
    void detach() noexcept;

  private:
    F32 _emitRate = 0.f;
    F32 _minSize = 1.f;
    F32 _maxSize = 1.f;
    U32 _seed = 0u;
    U32 _requiredChannels = to_U32(ParticleDataProperties::PROPERTIES_POS);
    U32 _burstCount = 0u;
    U64 _burstPeriodUS = 0u;
    U64 _untilBurstUS = 0u;
    U64 _queuedBurstCount = 0u;
    U64 _emittedCount = 0u;
    U64 _droppedCount = 0u;
    D64 _emissionRemainder = 0.0;
    float3 _position = VECTOR3_ZERO;
    quatf _orientation{};
    float3 _scale = VECTOR3_UNIT;
    bool _attached = false;
    vector<std::shared_ptr<const ParticleGenerator>> _particleGenerators;
};
}

#endif //DVD_PARTICLE_SOURCE_H_
