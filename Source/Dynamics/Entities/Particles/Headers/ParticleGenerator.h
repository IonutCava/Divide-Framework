/*
   Copyright (c) 2018 DIVIDE-Studio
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
#ifndef DVD_PARTICLE_GENERATOR_H_
#define DVD_PARTICLE_GENERATOR_H_

#include "ParticleData.h"

namespace Divide
{

class ParticleRandom
{
  public:
    explicit ParticleRandom(U64 state) noexcept : _state(state) {}

    [[nodiscard]] F32 range(F32 min, F32 max) noexcept;
    [[nodiscard]] float3 range(const float3& min, const float3& max) noexcept;
    [[nodiscard]] FColour4 range(const FColour4& min, const FColour4& max) noexcept;

  private:
    U64 _state;
};

struct ParticleSpawnSampler
{
    U64 _firstSequence;
    U32 _startIndex;
    U32 _seed;
    U32 _stream;

    [[nodiscard]] ParticleRandom random(U32 index) const noexcept;
};

NOINITVTABLE_CLASS(ParticleGenerator)
{
  public:
    virtual ~ParticleGenerator() = default;

    [[nodiscard]] virtual U32 requiredChannels() const noexcept { return 0u; }
    virtual void generate(const ParticleSpawnSampler& sampler,
                          U64 deltaTimeUS,
                          ParticleData& data,
                          U32 startIndex,
                          U32 endIndex) const = 0;
};

}
#endif //DVD_PARTICLE_GENERATOR_H_
