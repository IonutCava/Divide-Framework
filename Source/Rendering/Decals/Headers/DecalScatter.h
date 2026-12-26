/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_SCATTER_H_
#define DVD_DECAL_SCATTER_H_

#include "DecalTypes.h"

namespace Divide
{
namespace Decals
{
    class DecalStore;

    /// A decal on a surface that never moves. It projects along -_normal.
    struct ScatteredDecal
    {
        float3 _position{ 0.f, 0.f, 0.f };
        float3 _normal{ 0.f, 1.f, 0.f };
        /// Box size in metres: width, height and depth
        float3 _size{ 1.f, 1.f, 1.f };
        Angle::RADIANS_F _spin{ 0.f }; ///< Turn about the normal
        F32 _brightness{ 1.f };        ///< Scales the definition's colour
        U16 _definition{ 0u };         ///< Index into the names the decal was added with
    };

    /// Where the pool loaded a scattered definition
    struct ScatterDefinition
    {
        F32 _range{ 0.f }; ///< Metres at which its decals have faded out, 0 for a definition without a distance fade
        U16 _index{ INVALID_DEFINITION };
    };

    [[nodiscard]] Placement ScatterPlacement( const ScatteredDecal& decal, U16 definition ) noexcept;

    /// A fixed set of decals far larger than the store, which gives slots only to those near a viewer. Add every decal,
    /// build once, then update.
    class DecalScatter
    {
    public:
        void add( std::span<const Str<64>> definitionNames, std::span<const ScatteredDecal> decals );
        [[nodiscard]] std::span<const Str<64>> definitionNames() const noexcept { return _names; }

        /// definitions holds one entry for each of definitionNames(). Decals of a definition that did not load are left
        /// out.
        void build( std::span<const ScatterDefinition> definitions );

        /// Gives the decals within their range of a viewer a slot and takes it from the rest, the nearest first when they
        /// outnumber Config::Decals::MAX_SCATTERED_DECALS or the slots authored decals leave. Does nothing until a viewer
        /// has moved, and allocates nothing.
        void update( DecalStore& store, std::span<const float3> viewers );

        [[nodiscard]] size_t size() const noexcept { return _decals.size(); }
        [[nodiscard]] size_t activeCount() const noexcept { return _active.size(); }

    private:
        struct Candidate
        {
            F32 _distance{ 0.f };
            U32 _decal{ 0u };
        };

        [[nodiscard]] U32 columnOf( F32 x ) const noexcept;
        [[nodiscard]] U32 rowOf( F32 z ) const noexcept;
        [[nodiscard]] bool viewersMoved( std::span<const float3> viewers ) const noexcept;
        void gather( std::span<const float3> viewers );

        vector<Str<64>> _names;
        /// Row by row of the grid once built
        vector<ScatteredDecal> _decals;
        vector<ScatterDefinition> _definitions;
        /// Each cell's first decal, then their total
        vector<U32> _cellStarts;
        vector<U32> _slots;      ///< Per decal, its store slot or INVALID_SLOT
        vector<U32> _visits;     ///< Per decal, the last update that saw it in range
        vector<U32> _active;     ///< The decals that have a slot
        vector<Candidate> _candidates;
        std::array<float3, Config::MAX_LOCAL_PLAYER_COUNT> _viewers{};
        float2 _origin{ 0.f, 0.f };
        F32 _longestRange{ 0.f };
        U32 _columns{ 0u };
        U32 _rows{ 0u };
        U32 _visit{ 0u };
        U32 _viewerCount{ 0u };
        bool _built{ false };
    };

} // namespace Decals
} // namespace Divide

#endif //DVD_DECAL_SCATTER_H_
