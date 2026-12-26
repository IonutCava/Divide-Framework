// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "EngineConfig.h"
#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{
    /// The world point that one cascade's shadow texel grid turns about when the light moves. The texels at a receiver
    /// shift by its distance to this point times the angle, so it stays close to the camera. It only changes together
    /// with the light direction: under a still light, camera movement shifts the cascade by whole cells.
    struct CascadeGridAnchor
    {
        float3 _point{ VECTOR3_ZERO };
        float3 _center{ VECTOR3_ZERO };         ///< Snapped cascade centre of the last fit, a point of the current grid
        float3 _lightDirection{ VECTOR3_ZERO }; ///< Light direction of the last fit
    };

    /// Players share a light but look from different places, so each keeps its own grids
    class CascadeGridAnchors
    {
      public:
        [[nodiscard]] CascadeGridAnchor& at( const PlayerIndex player, const U8 split ) noexcept { return _anchors[player][split]; }

      private:
        std::array<std::array<CascadeGridAnchor, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT>, Config::MAX_LOCAL_PLAYER_COUNT> _anchors{};
    };
}
