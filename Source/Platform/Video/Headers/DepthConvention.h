// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_DEPTH_CONVENTION_H_
#define DVD_DEPTH_CONVENTION_H_

#include "EngineConfig.h"
#include "Platform/Video/Headers/RenderAPIEnums.h"

namespace Divide
{
    template<bool reverseDepth = Config::Depth::REVERSE_Z>
    inline constexpr F32 DepthNear = reverseDepth ? 1.f : 0.f;

    template<bool reverseDepth = Config::Depth::REVERSE_Z>
    inline constexpr F32 DepthFar = reverseDepth ? 0.f : 1.f;

    template<bool reverseDepth = Config::Depth::REVERSE_Z>
    [[nodiscard]] constexpr ComparisonFunction ToDeviceDepthCompare( const ComparisonFunction compare ) noexcept
    {
        if constexpr ( reverseDepth )
        {
            switch ( compare )
            {
                case ComparisonFunction::LESS:    return ComparisonFunction::GREATER;
                case ComparisonFunction::LEQUAL:  return ComparisonFunction::GEQUAL;
                case ComparisonFunction::GREATER: return ComparisonFunction::LESS;
                case ComparisonFunction::GEQUAL:  return ComparisonFunction::LEQUAL;
                default:                          return compare;
            }
        }
        else
        {
            return compare;
        }
    }

    template<bool reverseDepth = Config::Depth::REVERSE_Z>
    [[nodiscard]] constexpr F32 ToDeviceDepth( const F32 depth ) noexcept
    {
        if constexpr ( reverseDepth )
        {
            return 1.f - depth;
        }
        else
        {
            return depth;
        }
    }

    template<bool reverseDepth = Config::Depth::REVERSE_Z>
    [[nodiscard]] constexpr F32 ToDeviceDepthBias( const F32 bias ) noexcept
    {
        if constexpr ( reverseDepth )
        {
            return -bias;
        }
        else
        {
            return bias;
        }
    }

    template<bool reverseDepth = Config::Depth::REVERSE_Z>
    [[nodiscard]] constexpr std::array<std::string_view, 3> DepthConventionShaderDefines() noexcept
    {
        if constexpr ( reverseDepth )
        {
            return { "#define DEPTH_REVERSED 1", "#define DEPTH_NEAR 1.f", "#define DEPTH_FAR 0.f" };
        }
        else
        {
            return { "#define DEPTH_REVERSED 0", "#define DEPTH_NEAR 0.f", "#define DEPTH_FAR 1.f" };
        }
    }
} // namespace Divide

#endif //DVD_DEPTH_CONVENTION_H_
