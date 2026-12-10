#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#include "StartupLaunch.h"
#include "Platform/Headers/PlatformDataTypes.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Divide
{
    struct EngineCommandLineFlags
    {
        bool _disableCopyright{ false };
        bool _disableRenderAPIDebugging{ false };
        bool _disableAssertOnRenderAPIError{ false };
        bool _disableSPIRVForOpenGL{ false };
        bool _enableSPIRVForOpenGL{ false };
        // Keeps smoke incompatibility detection intact when startup parsing rejects duplicate editor flags.
        bool _disableEditor{ false };
    };

    /// Disable wins when both flags are given
    [[nodiscard]] constexpr bool ResolveSPIRVForOpenGL( const EngineCommandLineFlags& flags, const bool configured ) noexcept
    {
        return !flags._disableSPIRVForOpenGL && (flags._enableSPIRVForOpenGL || configured);
    }

    struct EngineCommandLine
    {
        I32 _argc{ 0 };
        char** _argv{ nullptr };
        EngineCommandLineFlags _flags{};
        bool _startupValid{ true };
        StartupLaunch::Options _startup{};
        std::string _startupParseError{}; // Reported from Kernel::initialize after configuration loads.
    };

    // Collects argv elements after the executable name and skips null entries.
    [[nodiscard]] bool CollectCommandLineArguments( I32 argc, char** argv, std::vector<std::string_view>& argumentsOut );
    [[nodiscard]] EngineCommandLine ParseEngineCommandLine( I32 argc, char** argv,
                                                            std::span<const std::string_view> arguments );
}
