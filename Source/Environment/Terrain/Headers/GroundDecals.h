// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_GROUND_DECALS_H_
#define DVD_GROUND_DECALS_H_

#include "Environment/Vegetation/Headers/PlantFoot.h"
#include "Rendering/Decals/Headers/DecalScatter.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{

/// A range one draw picks a value from
struct GroundDecalRange
{
    F32 _min{ 0.f };
    F32 _max{ 0.f };
};

/// A `<decal>` of a terrain's `<groundDecals>`: how often a site gets it and how it lies there
struct GroundDecalStyle
{
    Str<64> _definition;
    GroundDecalRange _size{ 1.f, 1.f };       ///< Metres across, on the ground
    GroundDecalRange _offset{ 0.f, 0.f };     ///< Metres from a plant, or past an edge and off the paint
    GroundDecalRange _brightness{ 1.f, 1.f };
    F32 _aspect{ 1.f };                       ///< Its second side as a multiple of the first
    F32 _depth{ 1.f };                        ///< Metres of ground height the box spans
    F32 _share{ 1.f };                        ///< Share of the sites that get it
    F32 _spacing{ 2.f };                      ///< Metres between sites along an edge
    bool _alongEdge{ false };                 ///< Lay the first side along the edge instead of at a random turn
};

/// Decals round the feet of plants. Offsets and sizes grow with the plant.
struct GroundDecalPlants
{
    vector<GroundDecalStyle> _styles;
    U32 _meshMask{ 0u };
};

/// Decals along the outline of what an image paints on the terrain
struct GroundDecalEdge
{
    string _file;
    vector<GroundDecalStyle> _styles;
    F32 _threshold{ 0.5f };
    U8 _channelMask{ 1u };
};

/// A terrain's `<groundDecals>` element. See Docs/Decisions/0075.
struct GroundDecalRules
{
    static constexpr F32 MIN_SPACING = 0.25f;
    static constexpr F32 MAX_SIZE    = 32.f;

    vector<GroundDecalPlants> _plants;
    vector<GroundDecalEdge> _edges;
};

/// Broken values are logged against source and replaced, and a decal without a name is ignored
[[nodiscard]] GroundDecalRules ReadGroundDecals( const XML::Node& descTree, std::string_view source );

/// A bit for each plant mesh the rules name that is not among numbers, both counted from zero
[[nodiscard]] U32 MissingPlantMeshes( const GroundDecalRules& rules, std::span<const U8> numbers ) noexcept;

/// A place on the outline of a painted area
struct GroundEdgePoint
{
    float2 _position{ 0.f, 0.f };
    float2 _outward{ 1.f, 0.f }; ///< Unit length, away from the paint
};

/// Which texels of a grid laid over a terrain are painted
struct GroundPaint
{
    [[nodiscard]] bool at( I32 x, I32 y ) const noexcept;

    vector<U8> _texels;
    float2 _origin{ 0.f, 0.f };
    float2 _texelSize{ 1.f, 1.f };
    U16 _width{ 0u };
    U16 _height{ 0u };
};

/// Every place the outline crosses between two texels, row by row
[[nodiscard]] vector<GroundEdgePoint> TraceGroundEdge( const GroundPaint& paint );

/// The decals a terrain lays on its ground and the definitions they index
class GroundDecals
{
public:
    /// The ground at a world position, or nothing past the terrain's border
    struct Ground
    {
        float3 _position{ 0.f, 0.f, 0.f };
        float3 _normal{ 0.f, 1.f, 0.f };
    };
    using GroundAt = DELEGATE<std::optional<Ground>, float2>;

    /// Every plant draws from its own position, so its decals do not depend on the order or number of the others
    void addPlants( const GroundDecalPlants& rule, std::span<const PlantFoot> plants, const GroundAt& groundAt );
    void addEdge( const GroundDecalEdge& rule, std::span<const GroundEdgePoint> edge, const GroundAt& groundAt );

    [[nodiscard]] std::span<const Str<64>> definitions() const noexcept { return _definitions; }
    [[nodiscard]] std::span<const Decals::ScatteredDecal> decals() const noexcept { return _decals; }

private:
    [[nodiscard]] U16 definitionIndex( const Str<64>& name );
    void lay( const GroundDecalStyle& style,
              float2 position,
              F32 width,
              Angle::RADIANS_F spin,
              F32 brightness,
              const GroundAt& groundAt );

    vector<Str<64>> _definitions;
    vector<Decals::ScatteredDecal> _decals;
    U32 _ruleCount{ 0u }; ///< Rules added so far, so that each draws numbers of its own
};

} // namespace Divide

#endif //DVD_GROUND_DECALS_H_
