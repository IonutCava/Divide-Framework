/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_UTILITY_TEXT_LABEL_H_
#define DVD_UTILITY_TEXT_LABEL_H_

#include "Colours.h"
#include "Core/Math/Headers/Dimension.h"
#include "Core/Headers/Hashable.h"

#include <EASTL/vector_map.h>

namespace Divide {

namespace Font {
    constexpr const char* DIVIDE_DEFAULT = "DroidSerif-Regular.ttf"; /*"Test.ttf"*/
    constexpr const char* BATANG = "batang.ttf";
    constexpr const char* DEJA_VU = "DejaVuSans.ttf";
    constexpr const char* DROID_SERIF = "DroidSerif-Regular.ttf";
    constexpr const char* DROID_SERIF_ITALIC = "DroidSerif-Italic.ttf";
    constexpr const char* DROID_SERIF_BOLD = "DroidSerif-Bold.ttf";
}

class TextLabelStyle final : public Hashable {
  protected:
    using TextLabelStyleMap = hashMap<size_t, TextLabelStyle>;
    static TextLabelStyleMap s_textLabelStyle;
    static SharedMutex s_textLableStyleMutex;
    static size_t s_defaultHashValue;

    using FontNameHashMap = eastl::vector_map<size_t, Str<64>>;
    static FontNameHashMap s_fontName;

  public:
    static const TextLabelStyle& get(size_t textLabelStyleHash);
    static const TextLabelStyle& get(size_t textLabelStyleHash, bool& styleFound);
    static const Str<64>& fontName(size_t fontNameHash);

    TextLabelStyle(const char* font, const UColour4& colour, U8 fontSize);

    [[nodiscard]] size_t getHash() const override;

    PROPERTY_RW(U8, fontSize, 1u);
    PROPERTY_RW(U8, width, 1u);
    PROPERTY_RW(F32, blurAmount, 0.f);
    PROPERTY_RW(F32, spacing, 0.f);
    PROPERTY_RW(U32, alignFlag, 0u); ///< Check font-stash alignment for details
    PROPERTY_RW(size_t, font, 0u);
    PROPERTY_RW(UColour4, colour, DefaultColours::BLACK_U8);
    PROPERTY_RW(bool, bold, false);
    PROPERTY_RW(bool, italic, false);
};

struct TextElement {
    using TextType = vector<eastl::string>;

    TextElement() = default;
    explicit TextElement(const TextLabelStyle& textLabelStyle, const RelativePosition2D& position);
    explicit TextElement(const size_t textLabelStyleHash, const RelativePosition2D& position);

    void text(const char* text, const bool multiLine);
    // Copy into the lines this element already owns. A plain assign copy-constructs
    // each string at its current size and drops the buffer reserved for later HUD text.
    void assignRetaining(const TextElement& source);

    PROPERTY_R(size_t, textLabelStyleHash, 0);
    PROPERTY_R(TextType, text);
    PROPERTY_RW(RelativePosition2D, position);
    // Zero alpha leaves the label unbacked. Padding is in render-target pixels.
    PROPERTY_RW(UColour4, backgroundColour, UColour4(0, 0, 0, 0));
    PROPERTY_RW(F32, backgroundPadding, 0.f);
};

struct TextElementBatch {
    using BatchType = vector<TextElement>;

    TextElementBatch() = default;
    explicit TextElementBatch(const TextElement& element);

    PROPERTY_RW(BatchType, data);
};

}  // namespace Divide

#endif //DVD_UTILITY_TEXT_LABEL_H_
