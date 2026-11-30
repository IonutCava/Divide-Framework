#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#include "Core/Headers/StartupLaunch.h"

#include <utility>

namespace Divide::Launcher
{
    template<typename Launch>
    bool DispatchLaunchIfSceneAvailable( const std::filesystem::path& projectRoot, const std::string_view sceneName,
                                         StartupLaunch::SceneDiscovery& discovery, Launch&& launch )
    {
        discovery = StartupLaunch::DiscoverScenes( projectRoot );
        for ( const StartupLaunch::SceneCandidate& scene : discovery._scenes )
        {
            if ( scene._name == sceneName && scene._launchable )
            {
                std::forward<Launch>( launch )();
                return true;
            }
        }
        return false;
    }
}
