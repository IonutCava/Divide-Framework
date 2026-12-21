// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCALAR_FIELD_H_
#define DVD_SCALAR_FIELD_H_

#include "MathVectors.h"

namespace Divide
{

/// A grid of scalars laid over a rectangle, stored row by row. A texel's value holds at its centre, half a texel in
/// from the rectangle's edges. The grid has no unit and no size in the world: its owner decides what a value and a
/// texel stand for.
class ScalarField
{
  public:
    ScalarField() = default;
    ScalarField( U16 width, U16 height, F32 value = 0.f );

    [[nodiscard]] U16 width() const noexcept { return _width; }
    [[nodiscard]] U16 height() const noexcept { return _height; }
    [[nodiscard]] bool empty() const noexcept { return _texels.empty(); }

    [[nodiscard]] F32& at( const U16 x, const U16 y ) noexcept { return _texels[to_size( y ) * _width + x]; }
    [[nodiscard]] F32 at( const U16 x, const U16 y ) const noexcept { return _texels[to_size( y ) * _width + x]; }

    /// The texel at (x, y). Coordinates outside the grid read the nearest texel on its edge. An empty field reads zero.
    [[nodiscard]] F32 clamped( I32 x, I32 y ) const noexcept;

    /// The value at uv, where (0, 0) and (1, 1) are opposite corners of the rectangle: bilinear between the four
    /// nearest texel centres. Positions past the outermost centres read the edge texels. An empty field reads zero.
    [[nodiscard]] F32 sample( float2 uv ) const noexcept;

    [[nodiscard]] std::span<F32> texels() noexcept { return { _texels.data(), _texels.size() }; }
    [[nodiscard]] std::span<const F32> texels() const noexcept { return { _texels.data(), _texels.size() }; }

    [[nodiscard]] bool operator==( const ScalarField& ) const = default;

  private:
    vector<F32> _texels;
    U16 _width = 0u;
    U16 _height = 0u;
};

/// What a distance field holds where there is nothing to measure a distance to
constexpr F32 SCALAR_FIELD_NO_DISTANCE = 1.e9f;

/// Replaces every texel with the mean of the (2 * radiusTexels + 1) squared texels around it. Texels past the grid's
/// edge count as the edge texel, so a constant field stays constant. A radius of zero changes nothing.
void BlurField( ScalarField& fieldInOut, U16 radiusTexels );

/// The distance from each texel's centre to the centre of the nearest texel holding at least threshold, with texels
/// texelSize apart along each axis: exact, in the unit of texelSize, and zero on those texels themselves.
/// SCALAR_FIELD_NO_DISTANCE everywhere when no texel holds that much.
[[nodiscard]] ScalarField DistanceField( const ScalarField& field, F32 threshold, float2 texelSize = float2{ 1.f, 1.f } );

/// DistanceField measured from both sides of a region's outline: inside the region, where texels hold at least
/// threshold, the distance to the nearest texel outside it, and outside the region minus the distance to the nearest
/// texel inside it. Neighbours across the outline are one texel either side of zero, so a bilinear sample crosses zero
/// between them. A field that is all region or none of it holds plus or minus SCALAR_FIELD_NO_DISTANCE.
[[nodiscard]] ScalarField SignedDistanceField( const ScalarField& field, F32 threshold, float2 texelSize = float2{ 1.f, 1.f } );

} //namespace Divide

#endif //DVD_SCALAR_FIELD_H_
