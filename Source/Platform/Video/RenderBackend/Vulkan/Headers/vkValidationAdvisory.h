// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "EngineConfig.h"

#include <vulkan/vulkan_core.h>

namespace Divide::VKUtil
{
    inline constexpr std::string_view VULKAN_LOADER_MESSAGE_ID = "Loader Message";

    /// The Vulkan loader reports its own diagnostics (manifest scanning, duplicate layer or driver
    /// registrations) as general-type messages with this ID. A warning there describes the system's
    /// installed drivers and layers, not the engine's API usage, so it is reported without failing a smoke run.
    /// Loader errors and loader messages carrying the validation or performance type stay fatal.
    [[nodiscard]] constexpr bool IsVulkanLoaderWarning( const bool warning,
                                                        const bool error,
                                                        const VkDebugUtilsMessageTypeFlagsEXT messageType,
                                                        const std::string_view messageID ) noexcept
    {
        return warning && !error &&
               messageType == VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT &&
               messageID == VULKAN_LOADER_MESSAGE_ID;
    }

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
