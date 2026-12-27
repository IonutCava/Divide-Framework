// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Editor/Headers/Editor.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"

namespace Divide
{
    TEST_CASE( "A loop without pictures sleeps until the next tick", "[kernel][none_renderer]" )
    {
        constexpr U64 framePeriodUS = Time::SecondsToMicroseconds<U64>( 1 ) / Config::TARGET_FRAME_RATE;

        LoopTimingData timing{};
        timing.freezeGameTime( false );

        SECTION( "It serves the network once per frame period while no tick is close" )
        {
            timing.accumulator( 0u );
            CHECK( timing.waitForNextTickUS( 0u ) == std::min( framePeriodUS, FIXED_UPDATE_RATE_US ) );
            CHECK( timing.waitForNextTickUS( 1000u ) == std::min( framePeriodUS, FIXED_UPDATE_RATE_US ) - 1000u );
        }

        SECTION( "It wakes up for a tick that is due sooner" )
        {
            timing.accumulator( FIXED_UPDATE_RATE_US - 5000u );
            CHECK( timing.waitForNextTickUS( 0u ) == 5000u );
            CHECK( timing.waitForNextTickUS( 3000u ) == 2000u );
        }

        SECTION( "It wakes up in time when ticks come faster or slower than normal" )
        {
            timing.accumulator( FIXED_UPDATE_RATE_US - 5000u );
            timing.tickRate( 1.05f );
            CHECK( timing.waitForNextTickUS( 0u ) == 4761u );
            timing.tickRate( 0.95f );
            CHECK( timing.waitForNextTickUS( 0u ) == 5263u );
        }

        SECTION( "The fraction of a microsecond that a changed rate leaves over counts towards the next tick" )
        {
            timing.accumulator( FIXED_UPDATE_RATE_US - 16666u );
            timing.tickRate( 0.9518f );
            timing.update( 9274u, FIXED_UPDATE_RATE_US );
            CHECK( timing.waitForNextTickUS( 8236u ) == 0u );

            timing.update( 9274u + 8236u, FIXED_UPDATE_RATE_US );
            CHECK( timing.accumulator() >= FIXED_UPDATE_RATE_US );
        }

        SECTION( "It does not sleep when a tick is late" )
        {
            timing.accumulator( FIXED_UPDATE_RATE_US );
            CHECK( timing.waitForNextTickUS( 0u ) == 0u );
            timing.accumulator( 0u );
            CHECK( timing.waitForNextTickUS( FIXED_UPDATE_RATE_US ) == 0u );
        }

        SECTION( "It still sleeps while game time is frozen" )
        {
            timing.freezeGameTime( true );
            timing.accumulator( FIXED_UPDATE_RATE_US );
            CHECK( timing.waitForNextTickUS( 0u ) == framePeriodUS );
        }
    }

    TEST_CASE( "The None renderer accepts work without reading shaders or images", "[resources][none_renderer]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ( "divide-none-renderer-" + std::to_string( suffix ) );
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
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        GFXDevice& gfx = context.gfx();
        CHECK( gfx.canRender() );
        REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( gfx ) == ErrorCode::NO_ERR );
        SCOPE_EXIT
        {
            Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( gfx );
        };
        CHECK_FALSE( gfx.canRender() );

        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        SECTION( "The editor stays closed" )
        {
            if constexpr ( Config::Build::ENABLE_EDITOR )
            {
                Editor& editor = context.editor();
                editor.toggle( true );
                editor.idle(); // opens a queued editor
                CHECK_FALSE( editor.running() );
                CHECK_FALSE( editor.inEditMode() );
            }
        }

        SECTION( "Buffers can be written and read" )
        {
            ShaderBufferDescriptor descriptor{};
            descriptor._name = "NONE_RENDERER_TEST";
            descriptor._ringBufferLength = 2u;
            descriptor._elementCount = 3u;
            descriptor._elementSize = 20u;
            descriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
            descriptor._updateFrequency = BufferUpdateFrequency::OFTEN;
            const ShaderBuffer_uptr buffer = gfx.newShaderBuffer( descriptor );
            REQUIRE( buffer != nullptr );

            // The write asserts if the buffer does not know its own size
            std::array<Byte, 60> data{};
            DIVIDE_UNUSED( buffer->writeData( { 0u, 3u }, data.data() ) );
            buffer->incQueue();
            DIVIDE_UNUSED( buffer->writeData( { 0u, 3u }, data.data() ) );
        }

        SECTION( "A shader loads without its source" )
        {
            ShaderModuleDescriptor module{};
            module._moduleType = ShaderType::COMPUTE;
            module._sourceFile = "noneRendererTestMissing.glsl";
            ResourceDescriptor<ShaderProgram> descriptor{ "none-renderer-test-shader" };
            descriptor._propertyDescriptor._modules.push_back( module );
            descriptor.waitForReady( true );
            Handle<ShaderProgram> program = CreateResource( descriptor );
            REQUIRE( program != INVALID_HANDLE<ShaderProgram> );
            CHECK( Get( program )->getState() == ResourceState::RES_LOADED );
            CHECK( Get( program )->recompile() );
            DestroyResource( program );
        }

        SECTION( "Every image of a texture array counts as one texel" )
        {
            ResourceDescriptor<Texture> descriptor{ "none-renderer-test-texture" };
            descriptor.assetName( "noneRendererTestMissingA.png,noneRendererTestMissingB.png" );
            descriptor.waitForReady( true );
            descriptor._propertyDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
            Handle<Texture> texture = CreateResource( descriptor );
            REQUIRE( texture != INVALID_HANDLE<Texture> );
            CHECK( Get( texture )->getState() == ResourceState::RES_LOADED );
            CHECK( Get( texture )->width() == 1u );
            CHECK( Get( texture )->height() == 1u );
            CHECK( Get( texture )->layerCount() == 2u );
            DestroyResource( texture );
        }
    }
}
