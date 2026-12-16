/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_PLACEHOLDERS_H_
#define DVD_DECAL_PLACEHOLDERS_H_

namespace Divide::Decals
{
    /// Built-in procedural layers of the decal texture arrays. Each value is also its layer index in all three arrays.
    /// They are greybox content: obviously synthetic, generated at load and owned by the project.
    enum class PlaceholderLayer : U8
    {
        /// Irregular dark red splat with a wet, low-roughness surface
        SPLAT = 0u,
        /// Dark crater with a raised rim and radial cracks
        BULLET_HOLE,
        /// Magenta and black checker; the black squares are metallic and glossy
        CHECKER,
        COUNT
    };

    namespace Names
    {
        static const char* placeholderLayer[] =
        {
            "SPLAT", "BULLET_HOLE", "CHECKER", "UNKNOWN"
        };
    }

    static_assert(std::size( Names::placeholderLayer ) == to_base( PlaceholderLayer::COUNT ) + 1u);

    /// RGBA8 texels of one layer in each array: colour (sRGB albedo, alpha opacity), normal (RG tangent normal,
    /// B roughness, A height) and surface (R occlusion, G metalness, B emissive mask). Each span holds size * size * 4 bytes.
    struct PlaceholderTexels
    {
        std::span<U8> _colour;
        std::span<U8> _normal;
        std::span<U8> _surface;
    };

    /// Deterministic: the same layer and size always produce the same texels. Returns false if a span is too small.
    [[nodiscard]] bool GeneratePlaceholderLayer( PlaceholderLayer layer, U16 size, const PlaceholderTexels& texelsOut ) noexcept;

} // namespace Divide::Decals

#endif //DVD_DECAL_PLACEHOLDERS_H_
