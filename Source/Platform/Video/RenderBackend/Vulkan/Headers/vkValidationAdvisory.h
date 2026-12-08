// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "EngineConfig.h"

#include "vkLoaderMessages.h"

namespace Divide::VKUtil
{
    [[nodiscard]] constexpr bool IsExcludedValidationAdvisory( const bool warning,
                                                               const bool error,
                                                               const std::string_view messageID,
                                                               const std::string_view message ) noexcept
    {
        if ( !warning || error )
        {
            return false;
        }

        for ( const Config::Vulkan::ValidationAdvisory& exclusion : Config::Vulkan::VALIDATION_ADVISORY_EXCLUSIONS )
        {
            if ( messageID == exclusion._messageID && message == exclusion._message )
            {
                return true;
            }
        }
        return false;
    }
}
