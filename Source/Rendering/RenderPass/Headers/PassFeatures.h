// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PASS_FEATURES_H_
#define DVD_PASS_FEATURES_H_

#include "Platform/Video/Headers/RenderAPIEnums.h"

namespace Divide
{
    struct PassFeatures
    {
        std::span<const char* const> _materialDefines{};
        bool _sceneLighting = true;
    };

    [[nodiscard]] constexpr PassFeatures FeaturesForStage( const RenderStage stage ) noexcept
    {
        if ( stage == RenderStage::NODE_PREVIEW )
        {
            static constexpr const char* STUDIO_DEFINES[] =
            {
                "NODE_PREVIEW_STUDIO", "NO_FOG", "NO_DECALS", "NO_SSAO", "NO_SSR",
                "DISABLE_WORLD_AO", "DISABLE_SHADOW_MAPPING"
            };
            return { STUDIO_DEFINES, false };
        }
        return {};
    }
}

#endif // DVD_PASS_FEATURES_H_
