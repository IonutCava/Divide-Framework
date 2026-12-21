// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TERRAIN_FIELDS_H_
#define DVD_TERRAIN_FIELDS_H_

#include "Core/Math/Headers/ScalarField.h"

namespace Divide
{

/// The environment fields a terrain derives from its heights. See Docs/Decisions/0040.
enum class TerrainField : U8
{
    /// Metres above the water level, or above the terrain's lowest point when it has no water
    HEIGHT = 0u,
    /// Degrees from level, 0 to 90
    SLOPE,
    /// -1 on a ridge to +1 in a hollow: how far the ground lies below its surroundings, per metre of distance to them
    HOLLOW,
    /// 0 dry to 1 wet: the stronger of how close the water is and how deep a broad hollow the ground lies in
    WETNESS,
    /// Metres across the ground to the nearest water, zero under it
    WATER,
    COUNT
};

/// How a terrain measures its environment fields. Distances are in metres.
struct TerrainFieldSettings
{
    static constexpr F32 MIN_SMOOTHING = 0.5f;
    static constexpr F32 MAX_SMOOTHING = 256.f;
    static constexpr F32 MIN_WATER_FADE = 0.01f;

    /// Distance over which slope and hollow are measured. Ground features smaller than this do not show in them.
    F32 _smoothing = 12.f;
    /// Height of the water surface, in the terrain's own heights. Read only with _hasWater.
    F32 _waterLevel = 0.f;
    /// Distance from the shoreline at which the water no longer wets the ground
    F32 _waterReach = 40.f;
    /// Height above the water level at which the water no longer wets the ground
    F32 _waterRise = 6.f;
    /// False for a terrain without water: nothing is near water and only hollows are wet
    bool _hasWater = false;

    [[nodiscard]] bool operator==( const TerrainFieldSettings& ) const = default;
};

struct TerrainFields
{
    [[nodiscard]] const ScalarField& operator[]( const TerrainField field ) const noexcept { return _fields[to_base( field )]; }
    [[nodiscard]] ScalarField& operator[]( const TerrainField field ) noexcept { return _fields[to_base( field )]; }

    std::array<ScalarField, to_base( TerrainField::COUNT )> _fields;
};

/// Measures every terrain field from the ground's height at each texel centre, in metres, with texels texelSize metres
/// apart along each axis. Measurements that reach past the grid read its edge texels, so the outermost smoothing
/// distance of a sloping terrain reads as a ridge or a hollow. The result follows from the arguments alone.
[[nodiscard]] TerrainFields BuildTerrainFields( const ScalarField& heights, float2 texelSize, const TerrainFieldSettings& settings );

} //namespace Divide

#endif //DVD_TERRAIN_FIELDS_H_
