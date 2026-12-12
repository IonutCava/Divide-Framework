// Copyright (c) 2026 DIVIDE-Studio

#pragma once

struct FONScontext;

namespace Divide
{
    struct AttributeMap;
    class TextLabelStyle;

    [[nodiscard]] AttributeMap CreateFontVertexFormat();

    /// Edge of the glyph atlas after one growth step; the current edge once it has reached Config::Font::ATLAS_MAX_SIZE
    [[nodiscard]] constexpr I32 NextFontAtlasSize( const I32 current ) noexcept
    {
        return current >= Config::Font::ATLAS_MAX_SIZE ? current : std::min( current * 2, Config::Font::ATLAS_MAX_SIZE );
    }

    /// Hands out each vertex slot of the ring at most once per frame. The slots of earlier draws of the frame are still
    /// read by the GPU, so once the ring is exhausted every later draw of the frame is dropped until reset().
    struct FontVertexSlots
    {
        [[nodiscard]] bool take( const U32 slotCount, U32& slotOut ) noexcept
        {
            if ( _exhausted || _next >= slotCount )
            {
                _exhausted = true;
                return false;
            }

            slotOut = _next++;
            return true;
        }

        void reset() noexcept
        {
            _next = 0u;
            _exhausted = false;
        }

        U32 _next = 0u;
        bool _exhausted = false;
    };

    /// Applies the font, blur, spacing, alignment, size and colour of a label style to the fontstash state
    void ApplyFontStyle( FONScontext* context, const TextLabelStyle& style, I32 font );
}
