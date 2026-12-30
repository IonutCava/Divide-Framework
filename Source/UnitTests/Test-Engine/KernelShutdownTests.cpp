// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"

namespace Divide
{
    TEST_CASE( "Render systems shut down when graphics never started", "[kernel][shutdown]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ( "divide-shutdown-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory / "Editor" } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            DIVIDE_UNUSED( removeDirectory( ResourcePath{ directory } ) );
        };

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            kernel.platformContext().terminate();
        };

        // All three run after every failed start, whatever stopped it, so none may touch resources or a pool that never existed
        GFXDevice& gfx = kernel.platformContext().gfx();
        ShadowMap::destroyShadowMaps( gfx );
        SceneEnvironmentProbePool::OnShutdown( gfx );
        Texture::OnShutdown();

        for ( U8 i = 0u; i < to_base( ShadowType::COUNT ); ++i )
        {
            CHECK( ShadowMap::getShadowMap( static_cast<ShadowType>( i ) )._rt == nullptr );
            CHECK( ShadowMap::getShadowMapCache( static_cast<ShadowType>( i ) )._rt == nullptr );
        }
    }
}
