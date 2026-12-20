// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SURFACE_HEIGHT_H_
#define DVD_SURFACE_HEIGHT_H_

#include "Platform/Video/Textures/Headers/TextureDescriptor.h"

namespace Divide
{
    // Relief maps store linear height in red. Alpha must never weight the mip filter.
    [[nodiscard]] inline TextureDescriptor SurfaceHeightDescriptor( const U16 layers = 0u ) noexcept
    {
        TextureDescriptor descriptor{};
        descriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        descriptor._layerCount = layers;
        descriptor._textureOptions._alphaChannelTransparency = false;
        descriptor._textureOptions._outputFormat = ImageTools::ImageOutputFormat::BC4;
        return descriptor;
    }
} // namespace Divide

#endif //DVD_SURFACE_HEIGHT_H_
