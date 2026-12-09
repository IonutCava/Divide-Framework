// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Textures/Headers/Texture.h"

namespace Divide
{
    TEST_CASE( "Resource descriptor hashes do not depend on earlier calls", "[resources]" )
    {
        ResourceDescriptor<Texture> descriptor{ "hash-test-texture" };
        const size_t first = descriptor.getHash();
        CHECK( descriptor.getHash() == first );
        CHECK( descriptor.getHash() == first );

        const ResourceDescriptor<Texture> fresh{ "hash-test-texture" };
        CHECK( fresh.getHash() == first );

        const ResourceDescriptor<Texture> copy = descriptor;
        CHECK( copy.getHash() == first );

        descriptor.assetName( "other-asset" );
        const size_t changed = descriptor.getHash();
        CHECK( changed != first );
        CHECK( descriptor.getHash() == changed );
    }

    TEST_CASE( "Loading the same descriptor twice reuses the cached resource", "[resources]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-descriptor-hash-fixture-" + std::to_string( suffix ));
        const auto editorDirectory = directory / "Editor";
        REQUIRE( createDirectory( ResourcePath{ editorDirectory } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        ResourceDescriptor<Texture> descriptor{ "descriptor-hash-texture" };
        descriptor.waitForReady( true );

        bool firstWasInCache = false;
        Handle<Texture> first = CreateResource( descriptor, firstWasInCache );
        SCOPE_EXIT { DestroyResource( first ); };
        REQUIRE( first != INVALID_HANDLE<Texture> );
        CHECK_FALSE( firstWasInCache );

        bool secondWasInCache = false;
        Handle<Texture> second = CreateResource( descriptor, secondWasInCache );
        SCOPE_EXIT { DestroyResource( second ); };
        CHECK( secondWasInCache );
        CHECK( second == first );

        const Texture* texture = Get( first );
        REQUIRE( texture != nullptr );
        CHECK( texture->descriptorHash() == descriptor.getHash() );
    }
}
