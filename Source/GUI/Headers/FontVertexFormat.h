// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide
{
    struct AttributeMap;

    [[nodiscard]] AttributeMap CreateFontVertexFormat();

    /// Edge of the glyph atlas after one growth step; the current edge once it has reached Config::Font::ATLAS_MAX_SIZE
    [[nodiscard]] constexpr I32 NextFontAtlasSize( const I32 current ) noexcept
    {
        return current >= Config::Font::ATLAS_MAX_SIZE ? current : std::min( current * 2, Config::Font::ATLAS_MAX_SIZE );
    }
}
