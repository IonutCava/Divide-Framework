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
#ifndef DVD_PARTICLE_BOX_GENERATOR_H_
#define DVD_PARTICLE_BOX_GENERATOR_H_

#include "Dynamics/Entities/Particles/Headers/ParticleGenerator.h"

namespace Divide {
struct ParticleBoxGenerator final : ParticleGenerator {
    [[nodiscard]] U32 requiredChannels() const noexcept override { return to_U32(ParticleDataProperties::PROPERTIES_POS); }
    void generate(const ParticleSpawnSampler& sampler,
                  U64 deltaTimeUS,
                  ParticleData& data,
                  U32 startIndex,
                  U32 endIndex) const override;

    void pos(const float3& pos) noexcept {
        _pos.set(pos);
        _posMin.set(_pos - _halfExtent);
        _posMax.set(_pos + _halfExtent);
    }

    void halfExtent(const float3& dist) noexcept {
        _halfExtent.set(dist);
        _posMin.set(_pos - _halfExtent);
        _posMax.set(_pos + _halfExtent);
    }

    /// Snaps spawn points to a grid around the centre. 0 leaves an axis continuous.
    void spacing(const float3& spacing) noexcept {
        _spacing.set(spacing);
    }

private:
    float3 _pos = VECTOR3_ZERO;
    float3 _halfExtent = VECTOR3_ZERO;
    float3 _spacing = VECTOR3_ZERO;
    float3 _posMin = VECTOR3_ZERO;
    float3 _posMax = VECTOR3_ZERO;
};
}

#endif //DVD_PARTICLE_BOX_GENERATOR_H_
