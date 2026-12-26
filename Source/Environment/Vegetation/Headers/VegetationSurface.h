// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VEGETATION_SURFACE_H_
#define DVD_VEGETATION_SURFACE_H_

namespace Divide
{

/// Tree meshes one terrain can grow
constexpr size_t MAX_VEGETATION_TREE_MESHES = 24u;

/// How one tree mesh's solid surfaces, such as bark and rock, meet the ground they stand on. Leaves take no part.
struct TreeSurfaceSettings
{
    F32 _groundHeight = 0.f; ///< Metres above the ground at which the foot has let go of the ground's colour. Zero for none.
    F32 _moss         = 0.f; ///< How much moss grows in deep shade, 0 to 1

    bool operator==( const TreeSurfaceSettings& ) const = default;
};

/// The moss that grows on tree meshes. None grows without both maps.
struct TreeMossSettings
{
    string _colourMap{};     ///< RGB colour, A height
    string _surfaceMap{};    ///< RG normal, B roughness
    F32    _tileSize = 1.f;  ///< Metres
};

} //namespace Divide

#endif //DVD_VEGETATION_SURFACE_H_
