// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VEGETATION_WIND_H_
#define DVD_VEGETATION_WIND_H_

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{

/// How grass answers the scene's wind (terrain descriptor `<grassWind>`). Angles are the turn of a blade's tip from
/// upright, in degrees per unit of wind strength. The wind's gusts come from the scene (WindGustSettings).
struct GrassWindSettings
{
    static constexpr F32 MAX_TURN_DEGREES = 60.f;
    static constexpr F32 MIN_FREQUENCY    = 0.05f;
    static constexpr F32 MAX_FREQUENCY    = 8.f;
    static constexpr F32 MAX_VARIETY      = 0.9f;

    /// How far a blade bows downwind in a full gust
    F32 _lean = 22.f;
    /// Share of the lean that remains in a lull, 0 to 1
    F32 _calm = 0.15f;
    /// How far a blade swings about its lean in a full gust
    F32 _sway = 2.f;
    /// Swings per second of an average blade. Limp blades swing slower and stiff ones faster.
    F32 _swayFrequency = 0.8f;
    /// How far the upper blade trembles in a full gust
    F32 _flutter = 1.2f;
    /// Trembles per second of an average blade
    F32 _flutterFrequency = 1.9f;
    /// Share of the sway that remains in a lull, 0 to 1. The flutter dies away completely.
    F32 _lullSway = 0.5f;
    /// How much blades differ in stiffness, rhythm and strength, from 0 (all alike)
    F32 _variety = 0.3f;
    /// How much stiffer the stem is than the tip: 0 bends evenly from root to tip, 1 keeps the bend in the upper blade
    F32 _stiffness = 0.7f;
    /// How much brighter the upper blades of a bowed clump read in a full gust, as a share of their colour
    F32 _gustHighlight = 0.35f;

    bool operator==( const GrassWindSettings& ) const = default;
};

/// How trees answer the scene's wind (terrain descriptor `<treeWind>`). Distances are shares of the tree's height per
/// unit of wind strength.
struct TreeWindSettings
{
    static constexpr F32 MAX_SHARE     = 0.25f;
    static constexpr F32 MIN_FREQUENCY = 0.02f;
    static constexpr F32 MAX_FREQUENCY = 8.f;
    static constexpr F32 MAX_VARIETY   = 0.9f;

    /// How far the top of a tree leans downwind in a full gust
    F32 _lean = 0.012f;
    /// Share of the lean that remains in a lull, 0 to 1
    F32 _calm = 0.25f;
    /// How far the top swings about its lean in a full gust
    F32 _sway = 0.006f;
    /// Swings per second of an average tree
    F32 _swayFrequency = 0.3f;
    /// How far the outer branches bob on their own
    F32 _branch = 0.008f;
    /// Bobs per second of a branch
    F32 _branchFrequency = 0.45f;
    /// How far leaves and twigs tremble in a full gust
    F32 _flutter = 0.0016f;
    /// Trembles per second of a leaf
    F32 _flutterFrequency = 2.6f;
    /// How much trees differ in stiffness and rhythm, from 0 (all alike)
    F32 _variety = 0.3f;

    bool operator==( const TreeWindSettings& ) const = default;
};

inline void HashVegetationWind( size_t& hashInOut, const GrassWindSettings& grass, const TreeWindSettings& trees ) noexcept
{
    Util::Hash_combine( hashInOut,
                        grass._lean,
                        grass._calm,
                        grass._sway,
                        grass._swayFrequency,
                        grass._flutter,
                        grass._flutterFrequency,
                        grass._lullSway,
                        grass._variety,
                        grass._stiffness,
                        grass._gustHighlight );
    Util::Hash_combine( hashInOut,
                        trees._lean,
                        trees._calm,
                        trees._sway,
                        trees._swayFrequency,
                        trees._branch,
                        trees._branchFrequency,
                        trees._flutter,
                        trees._flutterFrequency,
                        trees._variety );
}

/// Number of vec4 uniforms grass.glsl reads the grass wind from (dvd_grassWind)
constexpr size_t GRASS_WIND_UNIFORM_VECTORS = 3u;
using GrassWindUniforms = std::array<float4, GRASS_WIND_UNIFORM_VECTORS>;

/// The grass wind as grassWind.cmn reads it. bladeFadeStart and bladeFadeEnd are the camera distances between which
/// the blade groups inside a card stop moving on their own.
[[nodiscard]] inline GrassWindUniforms PackGrassWind( const GrassWindSettings& settings, const F32 bladeFadeStart, const F32 bladeFadeEnd ) noexcept
{
    constexpr F32 toRadians = std::numbers::pi_v<F32> / 180.f;
    return GrassWindUniforms{
        float4{ settings._lean * toRadians, settings._calm, settings._sway * toRadians, settings._flutter * toRadians },
        float4{ settings._swayFrequency, settings._flutterFrequency, settings._variety, settings._lullSway },
        float4{ settings._stiffness, settings._gustHighlight, bladeFadeStart, std::max( bladeFadeEnd, bladeFadeStart + 0.01f ) }
    };
}

/// Largest turn, in radians per unit of wind strength, the wind gives a blade's surface anywhere along it. The cull
/// shader and the bounds pad for it. Covers the limpest card's lean, the card's and its blade groups' sway, and both
/// flutters (grassWind.cmn).
[[nodiscard]] inline F32 GrassWindMaxTurn( const GrassWindSettings& settings ) noexcept
{
    constexpr F32 toRadians = std::numbers::pi_v<F32> / 180.f;
    return toRadians * (settings._lean * (1.f + settings._variety) * 1.15f + 2.5f * settings._sway + 2.2f * settings._flutter);
}

/// Largest distance, as a share of its cull radius per unit of wind strength, the wind moves any part of a tree
/// (treeWindOffset in tree.glsl). A tree is at most two cull radii tall. Per unit of each setting the parts move at most:
/// - trunk: the limpest tree's lean plus a sway of 1 along the wind and 0.5 across it, 1.12 together;
/// - branch: (1, 0.5, 0.18) along, across and up when both beats peak together, 1.13 together;
/// - flutter: 1 along, 1 across and 1 up when both beats peak, 1.73 together.
[[nodiscard]] inline F32 TreeWindPadding( const TreeWindSettings& settings ) noexcept
{
    return 2.f * (settings._lean * (1.f + settings._variety) + 1.15f * settings._sway + 1.15f * settings._branch + 1.75f * settings._flutter);
}

} // namespace Divide

#endif // DVD_VEGETATION_WIND_H_
