// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PlatformContext.h"
#include "Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Utility/Headers/Localization.h"

#include "Core/Debugging/Headers/DebugInterface.h"
#include "Networking/Headers/Client.h"
#include "Networking/Headers/Server.h"
#include "Editor/Headers/Editor.h"
#include "GUI/Headers/GUI.h"
#include "Physics/Headers/PXDevice.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/Input/Headers/InputHandler.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide {

PlatformContext::PlatformContext(Application& app)
  : _app(app)
  , _config(std::make_unique<Configuration>())
  , _debug(std::make_unique<DebugInterface>())
{
    const char* taskPoolNames[] =
    {
        "WORKER_THREAD",
        "BACKUP_THREAD",
        "RENDERER",
        "ASSET_LOADER"
    };

    static_assert(std::size(taskPoolNames) == to_base(TaskPoolType::COUNT));

    for ( U8 i = 0u; i < to_U8( TaskPoolType::COUNT ); ++i )
    {
        _taskPool[i] = std::make_unique<TaskPool>(taskPoolNames[i]);
    }
}

PlatformContext::~PlatformContext()
{
    ShutdownConditionalWait(*this);
    DIVIDE_ASSERT(_gfx == nullptr);
}

void PlatformContext::init(Kernel& kernel)
{
    DIVIDE_ASSERT(_gfx == nullptr);

    _kernel = &kernel;

    _inputHandler = std::make_unique<Input::InputHandler>( kernel, _app );
    _gfx = std::make_unique<GFXDevice>(*this);
    _sfx = std::make_unique<SFXDevice>(*this);
    _pfx = std::make_unique<PXDevice>(*this);
    _gui =  std::make_unique<GUI>( kernel );
    _networking = std::make_unique<Network>();

    _editor = (Config::Build::ENABLE_EDITOR ? std::make_unique<Editor>(*this) : nullptr);
}

void PlatformContext::terminate()
{
    _networking->close();

    _editor.reset();
    _networking.reset();
    _gui.reset();
    _pfx.reset();
    _sfx.reset();
    _gfx.reset();
    _inputHandler.reset();
}

void PlatformContext::idle(const bool fast, const U64 deltaTimeUSGame, const U64 deltaTimeUSApp )
{
    DIVIDE_ASSERT(Runtime::isMainThread());

    PROFILE_SCOPE_AUTO( Profiler::Category::IO );

    if (componentMask() & to_base(SystemComponentType::GFXDevice))
    {
        _gfx->idle(fast, deltaTimeUSGame, deltaTimeUSApp );
    }

    if (componentMask() & to_base(SystemComponentType::SFXDevice))
    {
        _sfx->idle();
    }

    if (componentMask() & to_base(SystemComponentType::PXDevice))
    {
        _pfx->idle();
    }

    if (componentMask() & to_base(SystemComponentType::DebugInterface))
    {
        _debug->idle(*this);
    } 
    
    if constexpr(Config::Build::ENABLE_EDITOR)
    {
        if (componentMask() & to_base(SystemComponentType::Editor))
        {
            _editor->idle();
        }
    }

    for (U8 i = 0u; i < to_U8( TaskPoolType::COUNT ); ++i)
    {
        Attorney::MainThreadTaskPool::flushCallbackQueue(*_taskPool[i]);
    }

    if ( !fast )
    {
        _networking->update();
    }
}

DisplayWindow& PlatformContext::mainWindow() noexcept
{
    return *app().windowManager().mainWindow();
}

const DisplayWindow& PlatformContext::mainWindow() const noexcept
{
    return *app().windowManager().mainWindow();
}

DisplayWindow& PlatformContext::activeWindow() noexcept
{
    return *app().windowManager().activeWindow();
}

const DisplayWindow& PlatformContext::activeWindow() const noexcept
{
    return *app().windowManager().activeWindow();
}

Kernel& PlatformContext::kernel() noexcept
{
    DIVIDE_ASSERT( _kernel != nullptr );
    return *_kernel;
}

const Kernel& PlatformContext::kernel() const noexcept
{
    DIVIDE_ASSERT(_kernel != nullptr);
    return *_kernel;
}

void PlatformContext::beginAssetLoad() noexcept
{
    DIVIDE_ASSERT( Runtime::isMainThread() );

    if ( _assetLoadDepth++ == 0u )
    {
        taskPool( TaskPoolType::ASSET_LOADER ).activeWorkerLimit( U32_MAX );
    }
}

void PlatformContext::endAssetLoad() noexcept
{
    DIVIDE_ASSERT( Runtime::isMainThread() && _assetLoadDepth > 0u );

    if ( --_assetLoadDepth == 0u )
    {
        taskPool( TaskPoolType::ASSET_LOADER ).activeWorkerLimit( to_U32( Kernel::RuntimeAssetLoaderThreadCount() ) );
    }
}

void PlatformContext::onThreadCreated(const TaskPoolType poolType, const size_t threadIndex, const std::thread::id& threadID ) const
{
    if ( poolType == TaskPoolType::ASSET_LOADER || poolType == TaskPoolType::RENDERER )
    {
        _gfx->onThreadCreated(threadIndex, threadID);

        if ( poolType == TaskPoolType::ASSET_LOADER )
        {
            ShaderProgram::OnThreadCreated(*_gfx, threadIndex, threadID);
        }
    }
}

ErrorCode PlatformContext::Network::init(const std::string_view serverIPAddress, const bool allowRemoteConnections)
{
    _client = std::make_unique<Networking::Client>();

    if (Networking::IsLocalHostAddress(serverIPAddress) || !client().connect(serverIPAddress, Networking::NetworkingPort))
    {
        _server = std::make_unique<Networking::Server>(Networking::NetworkingPort,
                                                       allowRemoteConnections ? Networking::ListenScope::ALL_INTERFACES
                                                                              : Networking::ListenScope::LOOPBACK);
        if (!_server->start())
        {
            const string reason = _server->startError();
            _server.reset();

            if (allowRemoteConnections)
            {
                Console::errorfn(LOCALE_STR("SERVER_CANNOT_HOST"), Networking::NetworkingPort, reason);
                _client.reset();
                return ErrorCode::NETWORK_SERVER_START_ERROR;
            }

            // Nobody else was going to join. The client stays unconnected, because whatever has the port is not this game
            Console::warnfn(LOCALE_STR("SERVER_NOT_STARTED"), Networking::NetworkingPort, reason);
            return ErrorCode::NO_ERR;
        }

        if (!client().connect(Networking::LocalHostAddress, Networking::NetworkingPort))
        {
            _server.reset();
            _client.reset();
            return ErrorCode::NETWORK_CONNECT_ERROR;
        }
    }

    return ErrorCode::NO_ERR;
}

void PlatformContext::Network::onChangeScene(const ResourcePath& sceneFolder, const U64 sceneID)
{
    if (_client != nullptr)
    {
        _client->sceneFolder(sceneFolder, sceneID);
    }
    if (_server != nullptr)
    {
        _server->sceneFolder(sceneFolder, sceneID);
    }
}

void PlatformContext::Network::close()
{
    //Should also disconnect
    _client.reset();
    //Should also shut down cleanly
    _server.reset();
}

void PlatformContext::Network::update()
{
    DIVIDE_ASSERT(_client != nullptr);
    _client->update();

    if ( _server != nullptr ) 
    {
        _server->update(SIZE_MAX, false);
    }
}

}; //namespace Divide
